// Standalone: java -cp groovy-all-2.4.21.jar groovy.ui.GroovyMain tools/jenkins/test_automation_retry_report.groovy
import groovy.json.JsonOutput
import groovy.json.JsonSlurper

def loader = new GroovyClassLoader(this.class.classLoader)
loader.parseClass('package com.cloudbees.groovy.cps; @interface NonCPS {}')

def files = [:], published = [:], graphs = [], archives = []
def build = [currentResult: 'SUCCESS']
def globRegex = { glob ->
    glob.toString().split('/', -1).collect { part ->
        part == '**' ? '(?:[^/]+/)*' : java.util.regex.Pattern.quote(part).replace('*', '\\E[^/]*\\Q') + '/'
    }.join('').replaceFirst('/$', '')
}
def binding = new Binding([
    env: [BUILD_NUMBER: '81', BUILD_URL: 'https://jenkins.example/job/test/81/'], currentBuild: build,
    findFiles: { options -> files.keySet().findAll { it ==~ globRegex(options.glob) }.sort().collect { [path: it] } },
    fileExists: { path -> files.containsKey(path.toString()) },
    readProperties: { options ->
        def props = new Properties()
        props.load(new StringReader(files[options.file.toString()]))
        props.collectEntries([:]) { k, v -> [(k): v] }
    },
    readJSON: { options -> new JsonSlurper().parseText(files[options.file.toString()]) },
    writeJSON: { options -> published[options.file] = JsonOutput.toJson(options.json) },
    writeFile: { options -> published[options.file] = options.text.toString() },
    archiveArtifacts: { options -> archives << options.artifacts },
    plot: { options -> graphs << options },
])
def reporter
def sandboxScope
if (Boolean.getBoolean('boxedwine.test.jenkinsSandbox')) {
    def setup = new GroovyShell(loader, new Binding([steps: binding])).evaluate('''
        import org.jenkinsci.plugins.scriptsecurity.sandbox.groovy.GroovySandbox
        import org.jenkinsci.plugins.scriptsecurity.sandbox.groovy.ClassLoaderWhitelist
        import org.jenkinsci.plugins.scriptsecurity.sandbox.whitelists.GenericWhitelist
        import org.jenkinsci.plugins.scriptsecurity.sandbox.whitelists.ProxyWhitelist
        import org.jenkinsci.plugins.scriptsecurity.sandbox.whitelists.AbstractWhitelist
        import java.lang.reflect.Method
        def shell = new GroovyShell(GroovySandbox.createSecureClassLoader(this.class.classLoader),
                                   steps, GroovySandbox.createSecureCompilerConfiguration())
        // A standalone Script has no Jenkins DSL dispatcher. Permit only the
        // explicitly mocked Pipeline steps; all Groovy/JDK calls use Jenkins's
        // installed default whitelist, with no controller approvals added.
        def mockSteps = new AbstractWhitelist() {
            boolean permitsMethod(Method method, Object receiver, Object[] arguments) {
                method.declaringClass == GroovyObject && method.name == 'invokeMethod' &&
                    receiver instanceof Script && arguments[0] in ['findFiles', 'readProperties',
                    'readJSON', 'fileExists', 'writeJSON', 'writeFile', 'archiveArtifacts', 'plot']
            }
        }
        def scope = new GroovySandbox().withWhitelist(new ProxyWhitelist(
            new ClassLoaderWhitelist(shell.classLoader), new GenericWhitelist(), mockSteps)).enter()
        try {
            def script = shell.parse(new File('tools/jenkins/automation_retry_report.groovy'))
            scope.close()
            scope = new GroovySandbox().withWhitelist(new ProxyWhitelist(
                new ClassLoaderWhitelist(script.class.classLoader), new GenericWhitelist(), mockSteps)).enter()
            [reporter: script, scope: scope]
        } catch (Throwable failure) { scope.close(); throw failure }
    ''')
    reporter = setup.reporter
    sandboxScope = setup.scope
} else {
    reporter = new GroovyShell(loader, binding).evaluate(new File('tools/jenkins/automation_retry_report.groovy'))
}
def nativeRun = { id, tag, exe, name, progress ->
    def root = "automation/automation-results/run-${id}".toString()
    files[root + '/run.properties'] = "schema=1\nbuildTag=${tag}\nexecutable=${exe}\nprofile=native-nvidia\nname=${name}\ncases=${progress.size()}\n" +
        progress.keySet().withIndex().collect { app, i -> "case.${i}=${app}\n" }.join('')
    progress.each { app, value -> if (value != null) files["${root}/${app}/case.properties".toString()] = "attempts=${value[0]}\nstatus=${value[1]}\n" }
    root
}
nativeRun('stale', 'old-build', 'Deploy/Win64/Boxedwine.exe', 'Performance', [old: [3, 'passed']])
def first = nativeRun('32', 'this-build', 'Deploy/Win32/Boxedwine.exe', 'Performance', [game: [1, 'passed'], skip: [1, 'skipped']])
def second = nativeRun('64', 'this-build', 'Deploy/Win64/Boxedwine.exe', 'Performance', [game: [3, 'passed']])
// Three phases in each attempt still mean two whole-case retries, not six.
(1..3).each { attempt -> ['install', 'install2', 'play'].each { phase ->
    files["${second}/game/attempt-${attempt}/${phase}/console.log".toString()] = 'log'
} }
files["${second}/game/attempt-1/play/failed.bmp".toString()] = 'image'
def nativeReport = reporter.nativeReport('Windows apps', 'automation', 'this-build', 'NVIDIA PC')
assert nativeReport.problems == [] && nativeReport.cases.size() == 3
assert nativeReport.cases.sum { it.retries } == 2
assert nativeReport.cases.find { it.target == 'Win64' }.diagnostics.size() == 10
assert !nativeReport.cases.any { it.app == 'old' }
try { reporter.nativeReport('Windows apps', 'automation', '', 'node'); assert false } catch (Exception expected) { assert expected.message.contains('BUILD_TAG') }
println 'PASS: stale build isolation, distinct Windows targets, whole-case counts, skipped profiles, diagnostic links'

// The two app architectures report independently from separate worker roots.
def copies = [:]
files.each { path, value ->
    if (path.startsWith(first + '/')) copies['win32/' + path] = value
    if (path.startsWith(second + '/')) copies['win64/' + path] = value
}
files.putAll(copies)
def splitNative = [
    'Windows Win32': reporter.nativeReport('Windows Win32', 'win32/automation', 'this-build', 'Windows', 1),
    'Windows Win64': reporter.nativeReport('Windows Win64', 'win64/automation', 'this-build', 'NVIDIA PC', 1)
]
assert splitNative.values().every { it.problems == [] }
assert splitNative['Windows Win32'].cases.every { it.target == 'Win32' && it.worker == 'Windows' }
assert splitNative['Windows Win64'].cases.every { it.target == 'Win64' && it.worker == 'NVIDIA PC' }
def splitData = [native: splitNative, browser: [:], browserPlan: [], errors: [:]]
def splitSummary = reporter.summarize(splitData, ['Windows Win32', 'Windows Win64'], 'SUCCESS', '82')
assert splitSummary.complete && splitSummary.totals.native == 2 && splitSummary.cases.size() == 3
splitNative.remove('Windows Win64')
assert !reporter.summarize(splitData, ['Windows Win32', 'Windows Win64'], 'ABORTED', '82').complete
assert reporter.nativeReport('Windows Win64', 'empty/automation', 'this-build', 'NVIDIA PC', 1).problems == ['0/1 native invocations reported']
println 'PASS: separate Windows architecture reports require both workers and one invocation each'

def browserRoot = 'project/emscripten/automation-results/81/jit/game'
(1..2).each { files["${browserRoot}/jit/game/attempt-${it}/chrome.log".toString()] = '' }
def browser = reporter.browserReport([target: 'jit', app: 'game'], 'Mac M4', browserRoot)
assert browser.attempts == 2 && browser.retries == 1 && browser.status == 'incomplete'
files[browserRoot + '/results.json'] = JsonOutput.toJson([[target: 'jit', app: 'game', passed: true, attempts: [[[:], [:]], [[:], [:]]]]])
browser = reporter.browserReport([target: 'jit', app: 'game'], 'Mac M4', browserRoot)
assert browser.status == 'passed' && browser.retries == 1
assert browser.path == browserRoot + '/jit/game' && browser.diagnostics.size() == 2
files[browserRoot + '/results.json'] = '{broken'
assert reporter.browserReport([target: 'jit', app: 'game'], 'Mac M4', browserRoot).status == 'incomplete'
files[browserRoot + '/results.json'] = JsonOutput.toJson([[target: 'st', app: 'other', passed: true, attempts: [[], []]]])
assert reporter.browserReport([target: 'jit', app: 'game'], 'Mac M4', browserRoot).status == 'incomplete'
println 'PASS: browser success, interrupted attempt, corrupt or mismatched summaries retain observed counts'

def data = [native: ['Windows apps': nativeReport], browser: ['jit/game': browser],
            browserPlan: [[id: 'jit/game', target: 'jit', app: 'game']], errors: [:]]
def summary = reporter.summarize(data, ['Windows apps'], 'SUCCESS', '81')
assert summary.complete && summary.totals == [total: 3, native: 2, browser: 1, retriedCases: 2]
assert reporter.description(summary) == 'Passed - 3 retries across 2 cases (native 2, browser 1)'
assert reporter.csv(summary).readLines()[1] == '3,2,1,'
// Ordinary serializable records survive a Pipeline checkpoint.
def stream = new ByteArrayOutputStream()
new ObjectOutputStream(stream).withCloseable { it.writeObject(data) }
assert new ObjectInputStream(new ByteArrayInputStream(stream.toByteArray())).readObject() == data

data.browserPlan.add([id: 'st/missing', target: 'st', app: 'missing'])
def incomplete = reporter.summarize(data, ['Windows apps', 'Linux x64'], 'ABORTED', '81')
assert !incomplete.complete && incomplete.totals.total == 3
assert incomplete.cases.find { it.app == 'missing' }.status == 'not-started'
assert reporter.description(incomplete).startsWith('Aborted - incomplete; at least 3 retries')
assert reporter.csv(incomplete).readLines()[1] == ',,,3'
data.browserPlan.remove(1)
nativeReport.cases.find { it.target == 'Win64' }.status = 'failed'
assert reporter.summarize(data, ['Windows apps'], 'FAILURE', '81').complete
assert reporter.summarize(data, ['Windows apps'], 'FAILURE', '81').totals.total == 3
println 'PASS: complete failures versus incomplete coverage, lower-bound graph series, checkpoint serialization'

// A failed first invocation must not make the skipped second invocation a zero.
files.remove(second + '/run.properties')
assert reporter.nativeReport('Windows apps', 'automation', 'this-build', 'node').problems == ['1/2 native invocations reported']
files[first + '/game/case.properties'] = 'attempts=2\nstatus=incomplete\n'
files.remove(first + '/skip/case.properties')
def partialNative = reporter.nativeReport('Windows apps', 'automation', 'this-build', 'node')
assert partialNative.cases.find { it.app == 'game' }.retries == 1
assert partialNative.cases.find { it.app == 'skip' }.status == 'not-started'
println 'PASS: native aborted progress and queued or unstarted cases'

def clean = [native: ['Windows apps': [cases: [[kind: 'native', target: 'Win32', app: '<script>&"', worker: 'PC<&', attempts: 1,
               retries: 0, status: 'passed', path: 'automation/a space/game', diagnostics: []]], problems: []]],
             browser: [:], browserPlan: [], errors: [:]]
reporter.publish(clean, ['Windows apps'])
assert build.description.startsWith('Passed - 0 retries')
assert archives == ['automation-retries/*']
assert published.keySet() == ['automation-retries/report.json', 'automation-retries/report.html', 'automation-retries/report.txt', 'automation-retries/counts.csv'] as Set
assert published['automation-retries/report.html'].contains('&lt;script&gt;&amp;&quot;')
assert !published['automation-retries/report.html'].contains('<script>')
assert published['automation-retries/report.html'].contains('artifact/automation/a%20space/game/')
assert graphs[0].csvFileName == 'automation-retries-history.csv' && graphs[0].keepRecords
assert graphs[0].csvSeries[0].url.endsWith('/81/artifact/automation-retries/report.html')
assert graphs[0].yaxisMinimum == '0'
assert published['automation-retries/counts.csv'].readLines()[1] == '0,0,0,'
println 'PASS: clean zero, publication, escaped HTML, artifact URLs, independent persistent graph'

// The Jenkins entry points preserve test outcomes when reporting breaks.
def warnings = []
def pipelineBinding = new Binding([env: [:], currentBuild: [currentResult: 'FAILURE'],
    echo: { message -> warnings.add(message.toString()) }])
def pipeline = new GroovyShell(loader, pipelineBinding).parse(new File('Jenkinsfile'))
pipeline.@automationRetryReporter = [
    nativeReport: { a, b, c, d, e -> throw new IOException('worker disconnected') },
    browserReport: { a, b, c -> throw new IOException('worker disconnected') },
    publish: { a, b -> throw new IOException('worker disconnected') }
]
pipeline.recordNativeRetries('Windows apps', 'automation')
pipeline.recordBrowserRetries([id: 'st/app'], 'node', 'results')
pipeline.publishAutomationRetries()
assert pipeline.automationRetries.errors.size() == 2
assert pipelineBinding.currentBuild.currentResult == 'FAILURE'
assert pipelineBinding.currentBuild.description == 'FAILURE - retry report unavailable'
assert warnings.size() == 3
pipeline.@automationRetryReporter = null
pipelineBinding.setVariable('fileExists', { path -> true })
pipelineBinding.setVariable('load', { path -> throw new InterruptedException('stop') })
try { pipeline.publishAutomationRetries(); assert false } catch (InterruptedException expected) { assert expected.message == 'stop' }
pipelineBinding.setVariable('load', { path -> throw new IOException('worker disconnected') })
pipeline.publishAutomationRetries()
assert pipelineBinding.currentBuild.currentResult == 'FAILURE'
println 'PASS: metrics failures preserve build results and user interruptions'

def completeCsvForPlugin = reporter.csv(summary)
def partialCsvForPlugin = reporter.csv(incomplete)
sandboxScope?.close()

// Optional local check against the installed Plot plugin's actual CSV reader.
// Supply its jars plus Jenkins core on the classpath; no controller is started.
if (Boolean.getBoolean('boxedwine.test.plotPlugin')) {
    new GroovyShell(loader, new Binding([completeCsv: completeCsvForPlugin, partialCsv: partialCsvForPlugin])).evaluate('''
        import hudson.FilePath
        import hudson.plugins.plot.CSVSeries
        def root = new File('test-results/retry-report/plugin-csv')
        root.mkdirs()
        def input = new File(root, 'counts.csv')
        def url = 'https://jenkins.example/job/test/81/artifact/automation-retries/report.html'
        def series = new CSVSeries('counts.csv', url, 'OFF', '', false)
        input.setText(completeCsv, 'UTF-8')
        def points = series.loadSeries(new FilePath(root), 81, System.out)
        assert points*.label == ['Total', 'Native', 'Browser']
        assert points*.yvalue == ['3', '2', '1']
        assert points.every { it.url == url }
        input.setText(partialCsv, 'UTF-8')
        points = series.loadSeries(new FilePath(root), 81, System.out)
        assert points*.label == ['Incomplete (at least)'] && points*.yvalue == ['3']
        println 'PASS: installed Plot CSV reader accepts complete and incomplete series with detail links'
    ''')
}
