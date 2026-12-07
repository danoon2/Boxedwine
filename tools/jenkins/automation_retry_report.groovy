import com.cloudbees.groovy.cps.NonCPS

// Loaded by Pipeline on agents. Return only serializable maps/lists/primitives;
// no controller filesystem access, credentials, or extra worker dependencies.
List diagnostics(String root, String kind) {
    def files = []
    def patterns = kind == 'native' ? ['**/console.log', '**/error.txt', '**/result.properties'] :
                                     ['attempt-*/chrome.log', 'attempt-*/*/result.json']
    (patterns + ['**/failed*.bmp']).each { pattern ->
        findFiles(glob: "${root}/${pattern}").each { file -> files.add(file.path.replace('\\', '/')) }
    }
    return files.sort()
}

Map nativeReport(String source, String root, String buildTag, String worker, int expectedInvocations = 2) {
    def rows = [], invocations = [], problems = []
    if (!buildTag) throw new Exception('BUILD_TAG is required to reject stale native results')
    findFiles(glob: "${root}/automation-results/run-*/run.properties").each { file ->
        def run = readProperties(file: file.path, charset: 'UTF-8')
        if (run.buildTag != buildTag) return
        if (run.schema != '1') throw new Exception('Unknown native retry report schema')
        def runRoot = file.path.replace('\\', '/').replaceFirst('/run.properties$', '')
        def executable = run.executable.replace('\\', '/')
        def target = source
        ['Win32', 'Win64', 'WinARM64'].each { arch -> if (executable.contains("/${arch}/")) target = arch }
        def invocation = "${run.name}/${target}".toString()
        if (invocations.contains(invocation)) problems.add("Duplicate invocation: ${invocation}".toString())
        invocations.add(invocation)
        int count = run.cases as int
        if (count < 1) problems.add("Empty invocation: ${invocation}".toString())
        for (int index = 0; index < count; index++) {
            def app = run["case.${index}"].toString()
            def path = "${runRoot}/${app}".toString()
            def progress = fileExists("${path}/case.properties") ?
                readProperties(file: "${path}/case.properties", charset: 'UTF-8') : [:]
            int attempts = (progress.attempts ?: '0') as int
            def status = progress.status ?: 'not-started'
            if (attempts < 0 || (attempts == 0 && status in ['passed', 'failed', 'skipped']) || !(status in ['passed', 'failed', 'skipped', 'incomplete', 'not-started'])) {
                throw new Exception("Invalid case progress: ${path}")
            }
            def row = [kind: 'native', source: source, target: target, worker: worker,
                       app: app, name: run.name, profile: run.profile, attempts: attempts,
                       retries: Math.max(0, attempts - 1), status: status, path: path, diagnostics: []]
            if (row.retries || status in ['failed', 'incomplete']) row.diagnostics = diagnostics(path, 'native')
            rows.add(row)
        }
    }
    // Each Windows app architecture has one invocation. Other stages have two:
    // apps + Cinebench, or Win32 + Win64 Cinebench. Detect missing invocations.
    if (invocations.size() != expectedInvocations) problems.add("${invocations.size()}/${expectedInvocations} native invocations reported".toString())
    return [cases: rows, problems: problems]
}

Map browserReport(Map task, String worker, String root) {
    // chrome.log is opened at the start of each whole-case attempt, before any
    // installer/play phase. It also survives a killed runner without results.json.
    def caseRoot = "${root}/${task.target}/${task.app}".toString()
    int attempts = findFiles(glob: "${caseRoot}/attempt-*/chrome.log").size()
    def row = [kind: 'browser', source: 'Emscripten', target: task.target.toString(), worker: worker,
               app: task.app.toString(), attempts: attempts, retries: Math.max(0, attempts - 1),
               status: attempts ? 'incomplete' : 'not-started', path: caseRoot, diagnostics: []]
    if (fileExists("${root}/results.json")) {
        try {
            def results = readJSON(file: "${root}/results.json", returnPojo: true)
            if (results.size() != 1 || results[0].app != task.app || results[0].target != task.target ||
                    !(results[0].passed instanceof Boolean) || !results[0].attempts ||
                    results[0].attempts.size() != attempts) {
                throw new Exception('Case summary does not match its attempt records')
            }
            row.status = results[0].passed ? 'passed' : 'failed'
        } catch (InterruptedException stopped) { throw stopped }
        catch (Exception failure) { row.problem = failure.message }
    }
    if (row.retries || row.status in ['failed', 'incomplete']) row.diagnostics = diagnostics(caseRoot, 'browser')
    return row
}

@NonCPS
Map summarize(Map data, List expectedSources, String result, String buildNumber) {
    def cases = [], problems = []
    expectedSources.each { source ->
        def report = data.native[source]
        if (report == null) problems.add("${source}: no report (stage not run or worker unavailable)".toString())
        else {
            cases.addAll(report.cases)
            report.problems.each { problems.add("${source}: ${it}".toString()) }
        }
    }
    if (data.browserPlan == null) problems.add('Browser case plan unavailable')
    else data.browserPlan.each { task ->
        def row = data.browser[task.id]
        cases.add(row ?: [kind: 'browser', source: 'Emscripten', target: task.target, app: task.app,
                          worker: '(not assigned)', attempts: 0, retries: 0, status: 'not-started',
                          path: '', diagnostics: []])
    }
    data.errors.each { key, value -> problems.add("${key}: ${value}".toString()) }
    int unfinished = cases.count { !(it.status in ['passed', 'failed', 'skipped']) }
    if (unfinished) problems.add("${unfinished} cases did not finish".toString())
    def totals = [total: 0, native: 0, browser: 0, retriedCases: 0]
    cases.each { row ->
        totals.total += row.retries
        totals[row.kind] += row.retries
        if (row.retries) totals.retriedCases++
    }
    cases.sort { a, b -> (b.retries <=> a.retries) ?: (a.kind <=> b.kind) ?: (a.target <=> b.target) ?: (a.app <=> b.app) }
    return [schema: 1, build: buildNumber, result: result, complete: problems.isEmpty(),
            totals: totals, problems: problems, cases: cases,
            definition: 'Retries are extra whole-case attempts. Install/play phases and recovery inputs are not retries. Native includes Cinebench.']
}

@NonCPS
String description(Map report) {
    def outcome = [SUCCESS: 'Passed', FAILURE: 'Failed', ABORTED: 'Aborted', UNSTABLE: 'Unstable'][report.result] ?: report.result
    def prefix = report.complete ? '' : 'incomplete; at least '
    return "${outcome} - ${prefix}${report.totals.total} retries across ${report.totals.retriedCases} cases (native ${report.totals.native}, browser ${report.totals.browser})".toString()
}

@NonCPS
String csv(Map report) {
    def values = report.complete ? "${report.totals.total},${report.totals.native},${report.totals.browser}," : ",,,${report.totals.total}"
    return "Total,Native,Browser,Incomplete (at least)\n${values}\n".toString()
}

@NonCPS
String escape(Object value) {
    return (value == null ? '' : value.toString()).replace('&', '&amp;').replace('<', '&lt;')
        .replace('>', '&gt;').replace('"', '&quot;').replace("'", '&#39;')
}

@NonCPS
String artifactUrl(String buildUrl, String path) {
    return buildUrl + 'artifact/' + path.replace('%', '%25').replace(' ', '%20').replace('#', '%23').replace('?', '%3F')
}

@NonCPS
String html(Map report, String buildUrl) {
    def output = '<!doctype html><html lang="en"><meta charset="utf-8"><title>Automation retries</title><body>'
    output += "<h1>Automation retries - build ${escape(report.build)}</h1><p>${escape(description(report))}</p>"
    output += "<p>${escape(report.definition)}</p><p>Incomplete builds appear only in the graph's <b>Incomplete (at least)</b> series. Missing coverage is never a clean zero.</p>"
    if (report.problems) output += '<h2>Incomplete coverage</h2><ul>' + report.problems.collect { "<li>${escape(it)}</li>" }.join('') + '</ul>'
    output += '<h2>Cases (retried cases first)</h2><table border="1" cellpadding="6"><thead><tr><th>App</th><th>Suite / target</th><th>Worker</th><th>Attempts</th><th>Retries</th><th>Outcome</th><th>Diagnostics</th></tr></thead><tbody>'
    report.cases.each { row ->
        def links = row.path ? "<a href=\"${escape(artifactUrl(buildUrl, row.path + '/'))}\">All attempts</a>" : ''
        row.diagnostics.each { path ->
            links += "<br><a href=\"${escape(artifactUrl(buildUrl, path))}\">${escape(path.substring(row.path.length() + 1))}</a>"
        }
        output += "<tr><td>${escape(row.app)}</td><td>${escape(row.kind)} / ${escape(row.target)}</td><td>${escape(row.worker)}</td><td>${row.attempts}</td><td>${row.retries}</td><td>${escape(row.status)}</td><td>${links}</td></tr>"
    }
    return output + '</tbody></table></body></html>\n'
}

void publish(Map data, List expectedSources) {
    def report = summarize(data, expectedSources, currentBuild.currentResult, env.BUILD_NUMBER)
    currentBuild.description = description(report)
    writeJSON file: 'automation-retries/report.json', json: report, pretty: 2
    writeFile file: 'automation-retries/report.html', text: html(report, env.BUILD_URL), encoding: 'UTF-8'
    def text = description(report) + '\n' + report.definition + '\n'
    report.problems.each { text += "INCOMPLETE: ${it}\n" }
    report.cases.each { row ->
        text += "${row.kind}/${row.target}/${row.app}: ${row.attempts} attempts, ${row.retries} retries, ${row.status}; worker ${row.worker}\n"
        if (row.path) text += '  ' + artifactUrl(env.BUILD_URL, row.path + '/') + '\n'
        row.diagnostics.each { text += '  ' + artifactUrl(env.BUILD_URL, it) + '\n' }
    }
    writeFile file: 'automation-retries/report.txt', text: text, encoding: 'UTF-8'
    writeFile file: 'automation-retries/counts.csv', text: csv(report), encoding: 'UTF-8'
    archiveArtifacts artifacts: 'automation-retries/*'
    // Keep a dedicated history CSV; never reuse Cinebench's plot.csv.
    plot csvFileName: 'automation-retries-history.csv',
         csvSeries: [[displayTableFlag: false, exclusionValues: '', inclusionFlag: 'OFF',
                      file: 'automation-retries/counts.csv', url: "${env.BUILD_URL}artifact/automation-retries/report.html"]],
         group: 'Automation', title: 'Automation retries', style: 'line',
         yaxis: 'Extra case attempts', yaxisMinimum: '0', keepRecords: true
}

return this
