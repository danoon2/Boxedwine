// Exercise the real pipeline and dispatcher without a controller or browsers.
// Usage: groovy tools/jenkins/test_emscripten_automation_pipeline.groovy [Jenkinsfile]
import groovy.json.JsonSlurper
import groovy.json.JsonOutput

def jenkinsfile = new File(args ? args[0] : 'Jenkinsfile')
def repo = jenkinsfile.parentFile ?: new File('.')
def baseManifest = new JsonSlurper().parse(new File(repo, 'tools/jenkins/emscripten-automation.json'))
def loader = new GroovyClassLoader(this.class.classLoader)
// The standalone Groovy installation does not include Jenkins's annotation.
loader.parseClass('package com.cloudbees.groovy.cps; @interface NonCPS {}')
def schedulerFile = new File(repo, 'tools/jenkins/emscripten_automation_scheduler.groovy')
def scheduler
def sandboxScope
// With Jenkins core and script-security jars on the classpath, exercise the
// dispatcher under the real default sandbox as well as the Pipeline mocks.
// The normal standalone invocation needs only Groovy.
if (Boolean.getBoolean('boxedwine.test.jenkinsSandbox')) {
    def sandboxSetup = new GroovyShell(loader, new Binding([sourceFile: schedulerFile])).evaluate('''
        import org.jenkinsci.plugins.scriptsecurity.sandbox.groovy.GroovySandbox
        import org.jenkinsci.plugins.scriptsecurity.sandbox.groovy.ClassLoaderWhitelist
        import org.jenkinsci.plugins.scriptsecurity.sandbox.whitelists.GenericWhitelist
        import org.jenkinsci.plugins.scriptsecurity.sandbox.whitelists.ProxyWhitelist
        def shell = new GroovyShell(GroovySandbox.createSecureClassLoader(this.class.classLoader),
                                   new Binding(), GroovySandbox.createSecureCompilerConfiguration())
        def scope = new GroovySandbox().withWhitelist(new ProxyWhitelist(
            new ClassLoaderWhitelist(shell.classLoader), new GenericWhitelist())).enter()
        try {
            [scheduler: shell.parse(sourceFile), scope: scope]
        } catch (Throwable failure) {
            scope.close()
            throw failure
        }
    ''')
    scheduler = sandboxSetup.scheduler
    sandboxScope = sandboxSetup.scope
} else {
    scheduler = new GroovyShell(loader).parse(schedulerFile)
}

try {
def targets = ['st', 'mt', 'jit', 'mtjit']
def declaration = jenkinsfile.text.split("stage \\('Emscripten App Automation'\\)")[1].split("stage \\('Linux ")[0]
assert declaration.contains('agent none')
// All dynamic Groovy loads precede every parallel stage: Jenkins serializes
// its loadedScripts map on JUnit saves, which can race a later load.
def firstStage = jenkinsfile.text.split("stage \\('GitHub Status'\\)")[1].split("stage \\('Test'\\)")[0]
assert firstStage.contains('initializeAutomationHelpers()')
assert (jenkinsfile.text =~ /\bload\s*\(?\s*['"]/).count == 3
def initializer = jenkinsfile.text.split('void initializeAutomationHelpers\\(\\)')[1].split('void recordNativeRetries')[0]
assert (initializer =~ /\bload\s*\(?\s*['"]/).count == 2
def postPublisher = jenkinsfile.text.split('void publishAutomationRetries\\(\\)')[1].split('// Notes:')[0]
assert (postPublisher =~ /\bload\s*\(?\s*['"]/).count == 1
def runningBranches = jenkinsfile.text.split('void recordNativeRetries')[1].split('void publishAutomationRetries')[0] +
    jenkinsfile.text.split('void publishAutomationRetries')[1].split('// Notes:')[1]
assert !(runningBranches =~ /\bload\s*\(?\s*['"]/).find()

// A short case must free its slot while a longer case remains active.
def sample = [apps: ['slow', 'medium', 'fast', 'heavy'], app_settings: [:]]
sample.apps.each { sample.app_settings[it] = [targets: ['st']] }
def eligible = [slow: ['arm', 'mac'], medium: ['arm', 'mac'], fast: ['arm', 'mac'], heavy: ['mac']]
def state = scheduler.createQueue(sample, eligible)
def armHistory = ['st/slow': 1000, 'st/medium': 500, 'st/fast': 100]
scheduler.registerWorker(state, 'arm', [slots: 2, case_seconds: armHistory])
armHistory['st/slow'] = 1
assert state.workers.arm.estimates['st/slow'] == 1000
scheduler.registerWorker(state, 'mac', [slots: 2, case_seconds: ['st/heavy': 2000]])
def first = scheduler.claimCase(state, 'arm')
assert first.task.id == 'st/slow'
def second = scheduler.claimCase(state, 'arm')
assert second.task.id == 'st/medium'
assert scheduler.hasPendingCase(state, 'arm')
assert !scheduler.hasPendingCase(state, 'other')
try { scheduler.claimCase(state, 'arm'); assert false } catch (Exception expected) { assert expected.class == Exception }
def third = scheduler.claimCase(state, 'mac')
assert third.task.id == 'st/heavy'
scheduler.finishCase(state, 'arm', second.task.id)
def refill = scheduler.claimCase(state, 'arm')
assert refill.task.id == 'st/fast' && state.running.containsKey(first.task.id)
assert !scheduler.hasPendingCase(state, 'mac')
assert [first.task.id, second.task.id, third.task.id, refill.task.id].toSet().size() == 4
// A checkpoint preserves outstanding ownership, with no duplicate claims.
def bytes = new ByteArrayOutputStream()
new ObjectOutputStream(bytes).withCloseable { it.writeObject(state) }
def restored = new ObjectInputStream(new ByteArrayInputStream(bytes.toByteArray())).readObject()
assert restored == state
try { scheduler.finishCase(restored, 'mac', first.task.id); assert false } catch (Exception expected) { assert expected.class == Exception }
scheduler.finishCase(restored, 'arm', first.task.id)
assert restored.completed.contains(first.task.id) && !restored.running.containsKey(first.task.id)
assert restored.pending.every { !restored.running.containsKey(it.id) }
println 'PASS: bounded claims, slow-first ordering, immediate refill, eligibility, checkpoint ownership'

// Cancellation stops both busy and idle workers from claiming additional work,
// survives a controller checkpoint, and retains pending cases for coverage checks.
def cancelled = scheduler.createQueue(sample, eligible)
scheduler.registerWorker(cancelled, 'arm', [slots: 2, case_seconds: armHistory])
scheduler.registerWorker(cancelled, 'mac', [slots: 2])
def interruptedLease = scheduler.claimCase(cancelled, 'arm')
def pendingBeforeStop = cancelled.pending.collect { it.id }
assert pendingBeforeStop.size() == 3
scheduler.cancelQueue(cancelled)
assert !scheduler.hasPendingCase(cancelled, 'mac')
bytes = new ByteArrayOutputStream()
new ObjectOutputStream(bytes).withCloseable { it.writeObject(cancelled) }
cancelled = new ObjectInputStream(new ByteArrayInputStream(bytes.toByteArray())).readObject()
assert scheduler.claimCase(cancelled, 'arm').status == 'done'
assert scheduler.claimCase(cancelled, 'mac').status == 'done'
assert cancelled.pending.collect { it.id } == pendingBeforeStop
scheduler.finishCase(cancelled, 'arm', interruptedLease.task.id)
assert scheduler.claimCase(cancelled, 'arm').status == 'done'
println 'PASS: cancellation prevents refill across workers and checkpoints'

// A case limit constrains its whole worker, survives checkpoints, and releases
// after completion without discarding the waiting lanes or affecting peers.
def limitedManifest = [apps: ['first', 'sensitive', 'next', 'last'], app_settings: [
    first: [targets: ['st']], sensitive: [targets: ['st'], max_parallel_cases: [st: 2]],
    next: [targets: ['st']], last: [targets: ['st']]]]
def limitedNodes = limitedManifest.apps.collectEntries { [(it): ['one', 'two']] }
def limited = scheduler.createQueue(limitedManifest, limitedNodes)
scheduler.registerWorker(limited, 'one', [slots: 4, case_seconds: ['st/first': 400, 'st/sensitive': 300, 'st/next': 200, 'st/last': 100]])
scheduler.registerWorker(limited, 'two', [slots: 1])
assert scheduler.claimCase(limited, 'one').task.id == 'st/first'
assert scheduler.claimCase(limited, 'one').task.id == 'st/sensitive'
assert scheduler.claimCase(limited, 'one').status == 'wait'
assert limited.pending.size() == 2 && limited.running.size() == 2
bytes = new ByteArrayOutputStream()
new ObjectOutputStream(bytes).withCloseable { it.writeObject(limited) }
limited = new ObjectInputStream(new ByteArrayInputStream(bytes.toByteArray())).readObject()
assert scheduler.claimCase(limited, 'one').status == 'wait'
assert scheduler.claimCase(limited, 'two').task.id == 'st/next'
scheduler.finishCase(limited, 'one', 'st/sensitive')
assert scheduler.claimCase(limited, 'one').task.id == 'st/last'

// A lower limit waits for existing work to drain before starting, and a worker
// smaller than the configured limit still cannot exceed its physical capacity.
limitedManifest.app_settings.sensitive.max_parallel_cases.st = 1
limited = scheduler.createQueue(limitedManifest, limitedNodes)
scheduler.registerWorker(limited, 'one', [slots: 4, case_seconds: ['st/first': 400, 'st/sensitive': 300, 'st/next': 200, 'st/last': 100]])
assert scheduler.claimCase(limited, 'one').task.id == 'st/first'
assert scheduler.claimCase(limited, 'one').status == 'wait'
scheduler.finishCase(limited, 'one', 'st/first')
assert scheduler.claimCase(limited, 'one').task.id == 'st/sensitive'
assert scheduler.claimCase(limited, 'one').status == 'wait'
scheduler.finishCase(limited, 'one', 'st/sensitive')
assert scheduler.claimCase(limited, 'one').status == 'run'
limitedManifest.app_settings.sensitive.max_parallel_cases.st = 2
limited = scheduler.createQueue(limitedManifest, limitedNodes)
scheduler.registerWorker(limited, 'one', [slots: 1, case_seconds: ['st/sensitive': 1000]])
assert scheduler.claimCase(limited, 'one').task.id == 'st/sensitive'
try { scheduler.claimCase(limited, 'one'); assert false } catch (Exception expected) {
    assert expected.message.startsWith('Browser capacity exceeded:')
}
['bad type': 'st', 'null map': null, 'unknown target': [other: 1],
 'disabled target': [jit: 1], 'zero': [st: 0], 'negative': [st: -1],
 'fractional': [st: 1.5], 'boolean': [st: true], 'text': [st: '4']].each { name, value ->
    limitedManifest.app_settings.sensitive.max_parallel_cases = value
    try {
        scheduler.createQueue(limitedManifest, limitedNodes)
        assert false: name
    } catch (Exception expected) {
        assert expected.message.contains('max_parallel_cases must map enabled targets to positive integers')
    }
}
println 'PASS: worker case limits, draining, checkpoint persistence, peer progress, release, validation'

[false, true].each { windowsMode ->
def unrestrictedWorker = windowsMode ? 'Windows Nvidia' : 'Linux Arm64 M1'
def workers = windowsMode ? ['Linux x64', 'Mac M4', unrestrictedWorker] : ['Linux x64', unrestrictedWorker, 'Mac M4']
def workerLabels = ['Linux x64': 'emscripten linux64', 'Mac M4': 'emscripten macArmv8']
workerLabels[unrestrictedWorker] = windowsMode ? 'windows emscriptenAutomation' : 'emscripten linuxArm64'
def capacities = ['Linux x64': 15, 'Mac M4': 6]
capacities[unrestrictedWorker] = windowsMode ? 15 : 3
def faultCase = windowsMode ? 'mt/abiword' : 'mt/daytona'
def invalidSettings = ['invalid empty targets': [], 'invalid duplicate targets': ['st', 'st'],
                       'invalid unknown targets': ['other'], 'invalid null targets': null,
                       'invalid string targets': 'st']
(['success', 'app failure', 'restore failure', 'prepare failure', 'user abort', 'abort with report failure',
  'shell SIGINT', 'shell SIGTERM', 'Windows CTRL_C exit', 'selective targets',
  'no eligible worker', 'unavailable required workers', 'low disk', 'required workers low disk'] + invalidSettings.keySet()).each { scenario ->
    def selectedScenario = System.getProperty('boxedwine.test.pipelineScenario')
    if (selectedScenario && selectedScenario != scenario) return
    def config = new JsonSlurper().parseText(JsonOutput.toJson(baseManifest))
    boolean invalid = invalidSettings.containsKey(scenario)
    if (scenario == 'selective targets' || invalid) {
        config.app_settings.abiword = [targets: invalid ? invalidSettings[scenario] : ['jit', 'st']]
        if (!invalid) config.app_settings.norse = [targets: ['mtjit']]
    }
    def selectedTargets = { app -> targets.findAll { (config.app_settings?.get(app)?.targets ?: targets).contains(it) } }
    def expected = invalid ? [] as Set : config.apps.collectMany { app -> selectedTargets(app).collect { "${it}/${app}".toString() } } as Set
    def environment = [WORKSPACE: '/workspace with spaces', BUILD_NUMBER: '42']
    def stashes = [:], runs = [], archives = [], reports = [], cleared = [], caseWorkers = [:], allocations = []
    def stageName = '', directory = ''
    int nodeDepth = 0, compileCount = 0, failures = 0, helperLoads = 0
    boolean dispatched = false, prepared = false
    def restoredStashes = [], workspaces = [], preparedWorkers = []
    def binding = new Binding([
        env: environment, scm: [:],
        node: { label, body ->
            assert nodeDepth == 0: 'Only the outer worker reservation may allocate an executor'
            if (dispatched) {
                assert workers.contains(label)
                assert !allocations.contains(label): 'Each machine gets exactly one pool'
                allocations << label
                environment.NODE_NAME = label
                environment.NODE_LABELS = workerLabels[label]
                prepared = false
                restoredStashes.clear()
            } else { assert label == 'emscripten && linux64' }
            nodeDepth++
            try { body() } finally { nodeDepth-- }
        },
        nodesByLabel: { options ->
            assert options.offline == false
            if (options.label == 'emscripten || emscriptenAutomation') return workers
            assert options.label == 'emscripten && (linux64 || macArmv8)'
            return scenario == 'no eligible worker' ? [] : ['Linux x64', 'Mac M4']
        },
        load: { name ->
            assert !dispatched && compileCount == 0: 'Helpers must be loaded before parallel work'
            helperLoads++
            if (name == 'tools/jenkins/automation_retry_report.groovy') return [browserReport: { task, worker, root ->
                assert runs.contains(task.id) && caseWorkers[task.id] == worker
                assert root == "project/emscripten/automation-results/42/${task.id}"
                [kind: 'browser', app: task.app, target: task.target, worker: worker,
                 attempts: 1, retries: 0, status: 'passed', path: root, diagnostics: []]
            }]
            assert name == 'tools/jenkins/emscripten_automation_scheduler.groovy'
            scheduler
        },
        ws: { path, body ->
            assert path.endsWith('@EmscriptenAppBuild') || path.endsWith('@EmscriptenApps')
            if (dispatched) workspaces << environment.NODE_NAME
            body()
        },
        stage: { name, body -> def before = stageName; stageName = name.toString(); try { body() } finally { stageName = before } },
        checkout: { ignored -> [GIT_COMMIT: 'tested-commit'] },
        retry: { count, body -> body() },
        readJSON: { options -> assert options.returnPojo; options.containsKey('text') ? new JsonSlurper().parseText(options.text) : config },
        writeJSON: { options -> assert options.json.node == environment.NODE_NAME && options.json.resources.slots == capacities[environment.NODE_NAME] },
        stash: { options -> stashes[options.name.toString()] = options.includes.toString() },
        parallel: { branches ->
            assert compileCount == 1
            if (nodeDepth == 0) {
                assert branches.keySet() == workers as Set
                dispatched = true
            } else {
                assert prepared && nodeDepth == 1
                assert branches.size() == capacities[environment.NODE_NAME]
                assert restoredStashes == ['emscripten-app-harness'] + targets.collect { "emscripten-app-${it}".toString() }
            }
            // Integration executes serially; the queue interleaving is tested above.
            branches.values().toList().reverseEach { it() }
        },
        dir: { path, body -> def before = directory; directory = path.toString(); try { body() } finally { directory = before } },
        deleteDir: { assert directory.startsWith('project/emscripten/automation-results/42/'); cleared << directory },
        unstash: { name ->
            assert stashes.containsKey(name.toString()) && nodeDepth == 1 && !prepared
            restoredStashes << name.toString()
            if (scenario == 'restore failure' && environment.NODE_NAME == 'Mac M4' && name == 'emscripten-app-mt') throw new IOException('Fixture missing stash')
        },
        withEnv: { values, body ->
            def before = new LinkedHashMap(environment)
            values.each { value -> def pair = value.toString().split('=', 2); environment[pair[0]] = pair[1] }
            try { body() } finally { environment.clear(); environment.putAll(before) }
        },
        timeout: { options, body -> assert nodeDepth == 1; body() },
        waitUntil: { options, body ->
            assert nodeDepth == 1 && options.quiet && options.initialRecurrencePeriod == 1000
            assert body() // Serial integration has no outstanding peer leases.
        },
        echo: { message -> assert message.startsWith('Running ') || message.startsWith('Insufficient disk space on ') },
        mockCommand: { argument ->
            if (argument instanceof Map && argument.returnStdout) {
                assert argument.returnStdout && argument.script.contains('emscripten_worker_resources.py')
                boolean lowDisk = (scenario == 'low disk' && environment.NODE_NAME == 'Mac M4') ||
                    (scenario == 'required workers low disk' && environment.NODE_NAME != unrestrictedWorker)
                return JsonOutput.toJson([slots: capacities[environment.NODE_NAME], cpu_limit: 15, ram_limit: 15,
                                          disk_free_bytes: lowDisk ? 4000000000L : 9000000000L, cache_growth_bytes: 9000000000L,
                                          case_seconds: ['st/abiword': 10, 'st/3dmark2001': 5000]])
            }
            def command = argument instanceof Map ? argument.script.toString() : argument.toString()
            if (command.contains('make automation')) { assert !dispatched; compileCount++; return }
            assert nodeDepth == 1
            if (command.contains('--prepare-only')) {
                assert !prepared && command.contains('--reuse-prepared') && restoredStashes.size() == 5
                preparedWorkers << environment.NODE_NAME
                if ((scenario == 'prepare failure' && environment.NODE_NAME == 'Mac M4') ||
                    (scenario == 'unavailable required workers' && environment.NODE_NAME != unrestrictedWorker)) throw new IOException('Fixture failed preparation')
                prepared = true
                return
            }
            assert prepared && command.contains('--prepared') && !command.contains('--reuse-prepared')
            assert command.contains('--retries 3'): 'CI demo cases must allow three total attempts'
            assert command.contains('--app') && command.contains('--target') && !command.contains('--port')
            def key = "${environment.BOXEDWINE_AUTOMATION_TARGET}/${environment.BOXEDWINE_AUTOMATION_APP}".toString()
            assert environment.BOXEDWINE_AUTOMATION_OUTPUT == "project/emscripten/automation-results/42/${key}"
            assert !runs.contains(key)
            runs << key
            caseWorkers[key] = environment.NODE_NAME
            def shellExit = { int status ->
                if (argument instanceof Map && argument.returnStatus) return status
                if (status != 0) throw new IOException("script returned exit code ${status}")
                return null
            }
            if (key == faultCase) {
                if (scenario == 'app failure') return shellExit(1)
                if (scenario in ['user abort', 'abort with report failure']) throw new InterruptedException('Fixture user abort')
                if (scenario == 'shell SIGINT') return shellExit(130)
                if (scenario == 'shell SIGTERM') return shellExit(143)
                if (scenario == 'Windows CTRL_C exit') return shellExit(-1073741510)
            }
            return shellExit(0)
        },
        catchError: { options, body ->
            assert options.buildResult == 'FAILURE' && options.stageResult == 'FAILURE' && !options.catchInterruptions
            try { body() } catch (IOException error) { failures++ }
        },
        error: { message -> throw new IOException(message.toString()) },
        archiveArtifacts: { options ->
            archives << options.artifacts.toString()
            if (scenario == 'abort with report failure' && options.artifacts.toString().endsWith("/${faultCase}/**/*")) {
                throw new IOException('Fixture archive failed during user abort')
            }
        },
        junit: { options -> reports << options.testResults.toString() },
    ])
    binding.setVariable('isUnix', { environment.NODE_NAME != 'Windows Nvidia' })
    binding.setVariable('sh', { argument ->
        assert environment.NODE_NAME != 'Windows Nvidia': 'Windows must never run bash'
        binding.getVariable('mockCommand').call(argument)
    })
    binding.setVariable('powershell', { argument ->
        assert environment.NODE_NAME == 'Windows Nvidia'
        def action = ['resources', 'prepare', 'case'].find { argument.script.endsWith("-Action '${it}'") }
        assert action && argument.script.startsWith('& tools/jenkins/run-emscripten-worker.ps1')
        assert (argument.returnStdout == true) == (action == 'resources')
        assert (argument.returnStatus == true) == (action == 'case')
        def equivalent = [:]
        equivalent.putAll(argument)
        equivalent.script = [resources: 'emscripten_worker_resources.py',
            prepare: '--reuse-prepared --prepare-only', case: '--prepared --retries 3 --app --target'][action]
        binding.getVariable('mockCommand').call(equivalent)
    })
    def pipeline = new GroovyShell(loader, binding).parse(jenkinsfile)
    pipeline.initializeAutomationHelpers()
    assert helperLoads == 2
    boolean aborted = false, rejected = false
    try { pipeline.runDistributedEmscriptenAutomation() }
    catch (InterruptedException error) {
        assert scenario in ['user abort', 'abort with report failure']
        assert error.message == 'Fixture user abort'
        aborted = true
    }
    catch (Exception error) {
        if (!(invalid || scenario in ['no eligible worker', 'unavailable required workers', 'required workers low disk', 'shell SIGINT', 'shell SIGTERM', 'Windows CTRL_C exit'])) throw error
        if (invalid) assert error.message.contains('abiword: targets must be a nonempty list of unique')
        if (scenario == 'no eligible worker') assert error.message.contains('no online worker')
        if (scenario in ['unavailable required workers', 'required workers low disk']) assert error.message.startsWith('Browser cases were not completed:')
        if (scenario in ['shell SIGINT', 'shell SIGTERM', 'Windows CTRL_C exit']) assert error.message.startsWith('Browser automation was interrupted;')
        rejected = true
    }
    assert nodeDepth == 0
    assert pipeline.automationRetries.browser.keySet() == runs as Set
    if (!invalid && scenario != 'no eligible worker') {
        assert pipeline.automationRetries.browserPlan.collect { it.id }.toSet() == expected
        assert !stashes['emscripten-app-harness'].contains('automation_retry_report.groovy')
    }
    if (invalid || scenario == 'no eligible worker') {
        assert rejected && !dispatched && allocations.isEmpty() && stashes.isEmpty() && runs.isEmpty()
    } else if (scenario in ['user abort', 'abort with report failure']) {
        assert aborted && allocations.size() < workers.size() && failures == 0
    } else if (scenario in ['shell SIGINT', 'shell SIGTERM', 'Windows CTRL_C exit']) {
        assert rejected && failures == 1 && runs.size() < expected.size()
        assert runs.last() == faultCase: 'No slot may claim new work after a terminated shell'
        assert reports.size() == runs.size()
    } else {
        assert allocations.toSet() == workers as Set
        assert stashes.size() == 5 && stashes['emscripten-app-harness'].contains('emscripten_worker_resources.py')
        assert stashes.values().every { !it.contains('automation-assets') && !it.contains('filesystem.zip') }
        // Serial workers drain all their eligible cases. Late arrivals must not
        // even restore the harness once nothing remains for them to run.
        if (scenario == 'success') assert workspaces == (windowsMode ? [unrestrictedWorker, 'Mac M4'] : ['Mac M4'])
        if (scenario == 'required workers low disk') assert preparedWorkers == [unrestrictedWorker]
        else if (scenario in ['restore failure', 'low disk']) assert preparedWorkers == workspaces - ['Mac M4']
        else assert preparedWorkers == workspaces
        def incomplete = scenario in ['unavailable required workers', 'required workers low disk']
        assert rejected == incomplete
        def expectedRuns = incomplete ? expected.findAll { !config.agent_labels.containsKey(it.split('/')[1]) } as Set : expected
        assert runs.size() == expectedRuns.size() && runs.toSet() == expectedRuns
        assert cleared.toSet().size() == expectedRuns.size() && reports.size() == expectedRuns.size()
        assert archives.findAll { it.endsWith('/**/*') }.size() == expectedRuns.size()
        assert failures == (scenario in ['success', 'selective targets', 'low disk', 'required workers low disk'] ? 0 : scenario == 'unavailable required workers' ? 2 : 1)
        caseWorkers.each { key, worker -> if (config.agent_labels.containsKey(key.split('/')[1])) assert worker != unrestrictedWorker }
    }
    println "PASS: ${windowsMode ? 'Windows pool' : 'Unix pool'} / ${scenario}"
    assert helperLoads == 2: 'No branch may reload a helper'
}
}
} finally {
    sandboxScope?.close()
}
