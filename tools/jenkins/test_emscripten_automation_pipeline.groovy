// Exercise the real Jenkinsfile helper without a controller, browsers, or network.
// Usage: groovy tools/jenkins/test_emscripten_automation_pipeline.groovy [Jenkinsfile]
import groovy.json.JsonSlurper
import groovy.json.JsonOutput

def jenkinsfile = new File(args ? args[0] : 'Jenkinsfile')
def baseManifest = new JsonSlurper().parse(new File(jenkinsfile.parentFile ?: new File('.'),
                                              'tools/jenkins/emscripten-automation.json'))
def targets = ['st', 'mt', 'jit', 'mtjit']
def appCount = baseManifest.apps.size()
assert appCount > 0
def declaration = jenkinsfile.text.split("stage \\('Emscripten App Automation'\\)")[1].split("stage \\('Linux ")[0]
assert declaration.contains('agent none')

def invalidSettings = ['invalid empty targets': [], 'invalid duplicate targets': ['st', 'st'],
                       'invalid unknown targets': ['other'], 'invalid null targets': null,
                       'invalid string targets': 'st']
(['success', 'app failure', 'restore failure', 'prepare failure', 'user abort', 'selective targets'] +
 invalidSettings.keySet()).each { scenario ->
    def manifest = new JsonSlurper().parseText(JsonOutput.toJson(baseManifest))
    boolean invalid = invalidSettings.containsKey(scenario)
    if (scenario == 'selective targets' || invalid) {
        manifest.app_settings.abiword = [targets: invalid ? invalidSettings[scenario] : ['jit', 'st']]
        if (!invalid) manifest.app_settings.norse = [targets: ['mtjit']]
    }
    def selectedTargets = { app ->
        def requested = manifest.app_settings?.get(app)?.targets ?: targets
        targets.findAll { requested.contains(it) }
    }
    def expected = invalid ? [] as Set : manifest.apps.collectMany { app ->
        selectedTargets(app).collect { target -> "${target}/${app}".toString() }
    } as Set
    def environment = [WORKSPACE: '/workspace with spaces', BUILD_NUMBER: '42']
    def workers = ['Linux x64', 'Linux Arm64 M1', 'Mac M4']
    def stashes = [:]
    def runs = []
    def archives = []
    def junitReports = []
    def cleared = []
    def caseWorkers = [:]
    def workerLabels = ['Linux x64': 'emscripten linux64', 'Linux Arm64 M1': 'emscripten linuxArm64', 'Mac M4': 'emscripten macArmv8']
    def parallelApps = [] as Set
    def restored = []
    def stageName = ''
    def directory = ''
    int nodeDepth = 0, compileCount = 0, failures = 0, allocations = 0, checkouts = 0, groups = 0, preparations = 0
    boolean dispatched = false, prepared = false
    def binding = new Binding([
        env: environment, scm: [:],
        node: { label, body ->
            assert nodeDepth == 0: 'The builder must release its executor; targets must reuse the demo executor'
            if (dispatched) {
                def app = stageName.split(' / ')[1]
                assert label == (manifest.agent_labels?.get(app) ?: 'emscripten')
                assert label in ['emscripten', 'emscripten && (linux64 || macArmv8)', 'emscripten && linuxArm64']
                def eligible = label == 'emscripten' ? workers : label == 'emscripten && linuxArm64' ? ['Linux Arm64 M1'] : ['Linux x64', 'Mac M4']
                environment.NODE_NAME = eligible[allocations++ % eligible.size()]
                environment.NODE_LABELS = workerLabels[environment.NODE_NAME]
                prepared = false
                restored.clear()
            } else {
                assert label == 'emscripten && linux64'
            }
            nodeDepth++
            try { body() } finally { nodeDepth-- }
        },
        ws: { path, body ->
            assert path.endsWith('@EmscriptenAppBuild') || path.endsWith('@EmscriptenApps')
            body()
        },
        stage: { name, body ->
            def before = stageName
            stageName = name.toString()
            try { body() } finally { stageName = before }
        },
        checkout: { ignored -> checkouts++; [GIT_COMMIT: 'tested-commit'] },
        retry: { count, body -> body() },
        readJSON: { options -> assert options.returnPojo; manifest },
        stash: { options -> stashes[options.name.toString()] = options.includes.toString() },
        parallel: { branches ->
            assert compileCount == 1 && checkouts == 1
            if (nodeDepth == 0) {
                assert branches.size() == manifest.apps.size()
                assert branches.keySet() == manifest.apps.collect { "Emscripten / ${it}".toString() } as Set
                dispatched = true
            } else {
                assert nodeDepth == 1 && prepared
                def app = stageName.split(' / ')[1]
                assert restored == ['emscripten-app-harness'] + selectedTargets(app).collect { "emscripten-app-${it}".toString() }
                assert branches.keySet() == selectedTargets(app).collect { "Emscripten ${it} / ${app}".toString() } as Set
                assert !(manifest.app_settings?.get(app)?.sequential_labels ?: []).any { environment.NODE_LABELS.split(' ').contains(it) }
                parallelApps << app
                groups++
            }
            // Execute in a different order to catch loop-variable capture mistakes.
            branches.values().toList().reverseEach { it() }
        },
        dir: { path, body ->
            def before = directory
            directory = path.toString()
            try { body() } finally { directory = before }
        },
        deleteDir: {
            assert directory.startsWith('project/emscripten/automation-results/42/')
            cleared << directory
        },
        unstash: { name ->
            assert stashes.containsKey(name.toString())
            assert nodeDepth == 1 && !prepared: 'Restore shared files before starting target branches'
            restored << name.toString()
            if (scenario == 'restore failure' && stageName == 'Emscripten / daytona' && name == 'emscripten-app-mt') {
                throw new IOException('Fixture missing stash')
            }
        },
        withEnv: { values, body ->
            def before = new LinkedHashMap(environment)
            values.each { value ->
                def pair = value.toString().split('=', 2)
                environment[pair[0]] = pair[1]
            }
            try { body() } finally { environment.clear(); environment.putAll(before) }
        },
        timeout: { options, body -> assert nodeDepth == 1; body() },
        echo: { message -> assert message.startsWith('Running ') && message.contains(' targets sequentially on ') },
        sh: { command ->
            if (command.contains('make automation')) {
                assert !dispatched
                compileCount++
                return
            }
            assert nodeDepth == 1
            if (command.contains('--prepare-only')) {
                assert !prepared && command.contains('--reuse-prepared')
                assert restored.size() == 1 + selectedTargets(stageName.split(' / ')[1]).size()
                preparations++
                if (scenario == 'prepare failure' && stageName == 'Emscripten / daytona') {
                    throw new IOException('Fixture failed preparation')
                }
                prepared = true
                return
            }
            assert prepared && command.contains('--prepared') && !command.contains('--reuse-prepared')
            assert command.contains('--app') && command.contains('--target')
            assert !command.contains('/usr/bin/google-chrome') && !command.contains('--port')
            def key = "${environment.BOXEDWINE_AUTOMATION_TARGET}/${environment.BOXEDWINE_AUTOMATION_APP}".toString()
            assert environment.BOXEDWINE_AUTOMATION_OUTPUT == "project/emscripten/automation-results/42/${key}"
            runs << key
            caseWorkers[key] = environment.NODE_NAME
            if (key == 'mt/daytona') {
                if (scenario == 'app failure') throw new IOException('Fixture failed app')
                if (scenario == 'user abort') throw new InterruptedException('Fixture user abort')
            }
        },
        catchError: { options, body ->
            assert options.buildResult == 'FAILURE' && options.stageResult == 'FAILURE'
            assert options.catchInterruptions == false
            try { body() } catch (IOException error) { failures++ }
        },
        error: { message -> throw new IllegalArgumentException(message.toString()) },
        archiveArtifacts: { options -> archives << options.artifacts.toString() },
        junit: { options -> junitReports << options.testResults.toString() },
    ])
    def pipeline = new GroovyShell(binding).parse(jenkinsfile)
    boolean aborted = false
    boolean invalidRejected = false
    try { pipeline.runDistributedEmscriptenAutomation() }
    catch (InterruptedException error) { assert scenario == 'user abort'; aborted = true }
    catch (IllegalArgumentException error) {
        assert invalid && error.message.contains('abiword: targets must be a nonempty list of unique')
        invalidRejected = true
    }
    assert nodeDepth == 0
    if (invalid) {
        assert invalidRejected && !dispatched && allocations == 0 && stashes.isEmpty()
        assert runs.isEmpty() && archives.isEmpty() && junitReports.isEmpty()
        println "PASS: ${scenario}"
        return
    }
    assert stashes.size() == 5
    assert stashes['emscripten-app-harness'].contains('webgl_build_identity.py')
    assert stashes.values().every { !it.contains('automation-assets') && !it.contains('filesystem.zip') }
    if (scenario == 'user abort') {
        assert aborted && allocations < appCount && failures == 0
    } else {
        def setupFailed = scenario in ['restore failure', 'prepare failure']
        def expectedRuns = setupFailed ? expected.findAll { !it.endsWith('/daytona') } as Set : expected
        assert !aborted && allocations == appCount
        assert groups == parallelApps.size()
        assert preparations == (scenario == 'restore failure' ? appCount - 1 : appCount)
        assert runs.size() == expectedRuns.size() && (runs as Set) == expectedRuns
        assert (cleared as Set).size() == expectedRuns.size()
        assert archives.size() == expectedRuns.size() && junitReports.size() == expectedRuns.size()
        assert (archives as Set).size() == expectedRuns.size() && (junitReports as Set).size() == expectedRuns.size()
        manifest.apps.findAll { !setupFailed || it != 'daytona' }.each { app ->
            assert selectedTargets(app).collect { caseWorkers["${it}/${app}".toString()] }.toSet().size() == 1
            if (app == 'firefight') assert caseWorkers['st/firefight'] != 'Linux Arm64 M1'
            if (app == 'movies') assert caseWorkers['st/movies'] == 'Linux Arm64 M1'
            def labels = workerLabels[caseWorkers["${selectedTargets(app)[0]}/${app}".toString()]].split(' ')
            def serial = (manifest.app_settings?.get(app)?.sequential_labels ?: []).any { labels.contains(it) }
            assert parallelApps.contains(app) == !serial
        }
        assert failures == (scenario in ['success', 'selective targets'] ? 0 : 1)
    }
    println "PASS: ${scenario}"
}
