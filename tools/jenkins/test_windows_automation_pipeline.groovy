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
    try { pipeline.runWindowsAppAutomation() } catch (Exception e) { failure = e }
    if (scenario.invalid) {
        assert failure instanceof IllegalArgumentException
        assert !commands && environment == null
    } else {
        assert environment == ["BOXEDWINE_NATIVE_GRAPHICS_PROFILE=${scenario.profile}".toString()]
        assert commands.size() == (scenario.fail ? 1 : 2)
        assert commands[0].contains('Deploy\\Win32\\Boxedwine.exe')
        if (!scenario.fail) assert commands[1].contains('Deploy\\Win64\\Boxedwine_console.exe')
        commands.each { command ->
            assert command.contains('-graphics-profile "%BOXEDWINE_NATIVE_GRAPHICS_PROFILE%"')
            assert command.contains('-attempts 3')
            assert command.contains('-user-reg fs/user.reg')
        }
        assert scenario.fail ? failure.is(runnerFailure) : failure == null
    }
    println "PASS: ${scenario.name}"
}
