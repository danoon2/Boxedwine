// Exercise the actual Windows app launcher with each supported node setting.
// Usage: groovy tools/jenkins/test_windows_automation_pipeline.groovy [Jenkinsfile]
def jenkinsfile = new File(args ? args[0] : 'Jenkinsfile')
def loader = new GroovyClassLoader(this.class.classLoader)
loader.parseClass('package com.cloudbees.groovy.cps; @interface NonCPS {}')

def scenarios = [
    [name: 'default Intel', value: null, profile: 'native-intel'],
    [name: 'blank default', value: ' ', profile: 'native-intel'],
    [name: 'explicit Intel', value: 'native-intel', profile: 'native-intel'],
    [name: 'NVIDIA node', value: ' native-nvidia ', profile: 'native-nvidia'],
    [name: 'unsupported profile', value: 'native-adreno', invalid: true],
    [name: 'invalid batch input', value: 'native-nvidia" & exit 0', invalid: true],
    [name: 'runner failure', value: 'native-nvidia', profile: 'native-nvidia', fail: true],
]
['Win32', 'Win64'].each { target ->
scenarios.each { scenario ->
    def commands = []
    def environment = null
    def runnerFailure = new IOException('Win32 runner failed')
    def binding = new Binding([
        env: [BOXEDWINE_NATIVE_GRAPHICS_PROFILE: scenario.value],
        echo: { message -> },
        error: { message -> throw new IllegalArgumentException(message.toString()) },
        withEnv: { values, body -> environment = values*.toString(); body() },
        bat: { command ->
            commands << command.toString()
            if (scenario.fail) throw runnerFailure
        },
    ])
    def pipeline = new GroovyShell(loader, binding).parse(jenkinsfile)
    def failure = null
    try { pipeline.runWindowsAppAutomation(target) } catch (Exception e) { failure = e }
    if (scenario.invalid) {
        assert failure instanceof IllegalArgumentException
        assert !commands && environment == null
    } else {
        def executable = target == 'Win32' ? 'Win32\\Boxedwine.exe' : 'Win64\\Boxedwine_console.exe'
        assert environment == ["BOXEDWINE_NATIVE_GRAPHICS_PROFILE=${scenario.profile}".toString(),
                               "BOXEDWINE_NATIVE_EXECUTABLE=${executable}".toString()]
        assert commands.size() == 1
        assert commands[0].contains('Deploy\\%BOXEDWINE_NATIVE_EXECUTABLE%')
        commands.each { command ->
            assert command.contains('-graphics-profile "%BOXEDWINE_NATIVE_GRAPHICS_PROFILE%"')
            assert command.contains('-attempts 3')
            assert command.contains('-user-reg fs/user.reg')
        }
        assert scenario.fail ? failure.is(runnerFailure) : failure == null
    }
    println "PASS: ${target} ${scenario.name}"
}
}

['WinARM64', 'Win32" & exit 0'].each { target ->
    def pipeline = new GroovyShell(loader, new Binding([
        error: { message -> throw new IllegalArgumentException(message.toString()) }
    ])).parse(jenkinsfile)
    try { pipeline.runWindowsAppAutomation(target); assert false }
    catch (IllegalArgumentException expected) { assert expected.message.startsWith('Unsupported Windows automation target:') }
    try { pipeline.runWindowsAutomation(target); assert false }
    catch (IllegalArgumentException expected) { assert expected.message.startsWith('Unsupported Windows automation target:') }
}
println 'PASS: unsupported architecture rejected before reserving workspace or launching commands'

// Evaluate the real declarative layout, then execute each captured stage on a
// different simulated node. Failures in one stage must leave the other runnable.
['success', 'Win32 runner failure', 'Win64 prepare failure', 'Win32 interrupted', 'Win32 cleanup failure'].each { scenario ->
    def stages = [:], currentStage = null, parallelDepth = 0
    def env = [BUILD_TAG: 'this-build']
    def workspaces = [], runners = [], reports = [], archives = [], stops = []
    def failure = scenario.contains('interrupted') ? new InterruptedException('stop') : new IOException(scenario)
    def environment = { values, body ->
        def saved = new LinkedHashMap(env)
        values.each { value -> def pair = value.toString().split('=', 2); env[pair[0]] = pair[1] }
        try { body() } finally { env.clear(); env.putAll(saved) }
    }
    def binding = new Binding([
        env: env, scm: [:], none: null,
        pipeline: { body -> body() }, options: { ignored -> }, stages: { body -> body() }, post: { ignored -> },
        parallel: { body -> parallelDepth++; try { body() } finally { parallelDepth-- } },
        stage: { name, body ->
            if (name == 'Automation') body()
            else if (name in ['Windows Win32 Automation', 'Windows Win64 Automation']) {
                assert parallelDepth == 1
                currentStage = name
                stages[name] = [:]
                body()
                currentStage = null
            }
        },
        agent: { value -> if (value instanceof Closure) value() },
        label: { value -> stages[currentStage].label = value },
        steps: { body -> stages[currentStage].body = body }, script: { body -> body() },
        retry: { count, body -> body() }, checkout: { ignored -> [GIT_COMMIT: 'tested'] },
        ws: { path, body ->
            def saved = env.WORKSPACE
            env.WORKSPACE = path.toString()
            workspaces << env.WORKSPACE
            try { body() } finally { env.WORKSPACE = saved }
        },
        dir: { path, body -> assert path == 'automation'; body() },
        isUnix: { false }, unstash: { name -> assert name in ['automationRunner', 'windows'] },
        echo: { ignored -> }, error: { message -> throw new IllegalArgumentException(message.toString()) },
        withEnv: environment,
        powershell: { command ->
            if (command.contains('stop-windows-automation')) stops << [workspace: env.WORKSPACE, command: command]
            if (scenario == 'Win64 prepare failure' && env.WORKSPACE.endsWith('@Win64Automation') && command.contains('-RemoveAutomation')) throw failure
            if (scenario == 'Win32 cleanup failure' && env.WORKSPACE.endsWith('@Win32Automation') && command.endsWith('stop-windows-automation.ps1')) throw failure
        },
        bat: { command ->
            if (command.contains('java -jar')) {
                runners << [worker: env.NODE_NAME, executable: env.BOXEDWINE_NATIVE_EXECUTABLE,
                            profile: env.BOXEDWINE_NATIVE_GRAPHICS_PROFILE, workspace: env.WORKSPACE]
                if (scenario in ['Win32 runner failure', 'Win32 interrupted'] && env.WORKSPACE.endsWith('@Win32Automation')) throw failure
            }
        },
        load: { path ->
            assert path == 'tools/jenkins/automation_retry_report.groovy'
            [nativeReport: { source, root, tag, worker, count ->
                reports << [source: source.toString(), root: root, tag: tag, worker: worker, count: count, workspace: env.WORKSPACE]
                [cases: [], problems: []]
            }]
        },
        archiveArtifacts: { settings ->
            assert settings.artifacts == 'automation/automation-results/**/*' && settings.allowEmptyArchive
            archives << env.WORKSPACE
        },
    ])
    def pipeline = new GroovyShell(loader, binding).parse(jenkinsfile)
    pipeline.run()
    pipeline.@automationRetryReporter = binding.getVariable('load')('tools/jenkins/automation_retry_report.groovy')
    assert stages.keySet() == ['Windows Win32 Automation', 'Windows Win64 Automation'] as Set
    def failures = []
    ['Win32', 'Win64'].eachWithIndex { target, index ->
        def worker = index == 0 ? 'Windows' : 'Windows Nvidia'
        env.NODE_NAME = worker
        env.WORKSPACE = "C:/agents/${worker}/workspace".toString()
        env.BOXEDWINE_NATIVE_GRAPHICS_PROFILE = index == 0 ? null : 'native-nvidia'
        def stage = stages["Windows ${target} Automation".toString()]
        assert stage.label == 'windows'
        try { stage.body() } catch (Exception error) { failures << error }
    }
    assert failures.size() == (scenario == 'success' ? 0 : 1)
    if (failures) assert failures[0].is(failure)
    assert workspaces == ['C:/agents/Windows/workspace@Win32Automation', 'C:/agents/Windows Nvidia/workspace@Win64Automation']
    assert archives == workspaces && reports*.workspace == workspaces
    assert reports*.source == ['Windows Win32', 'Windows Win64'] && reports*.count == [1, 1]
    assert reports*.worker == ['Windows', 'Windows Nvidia'] && reports.every { it.tag == 'this-build' }
    assert stops.size() == 4 && stops.count { !it.command.contains('-RemoveAutomation') } == 2
    assert runners.size() == (scenario == 'Win64 prepare failure' ? 1 : 2)
    assert runners[0].executable == 'Win32\\Boxedwine.exe' && runners[0].profile == 'native-intel'
    if (runners.size() == 2) assert runners[1].executable == 'Win64\\Boxedwine_console.exe' && runners[1].profile == 'native-nvidia'
    println "PASS: parallel architecture stages, workspace isolation, cleanup and reports: ${scenario}"
}
