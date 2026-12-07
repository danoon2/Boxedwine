// Exercise the real benchmark wrapper with successful and failed runner results.
// Usage: groovy tools/jenkins/test_cinebench_pipeline.groovy [Jenkinsfile]
def jenkinsfile = new File(args ? args[0] : 'Jenkinsfile')
def loader = new GroovyClassLoader(this.class.classLoader)
loader.parseClass('package com.cloudbees.groovy.cps; @interface NonCPS {}')

def name = 'Cinebench-Test'
def resultPath = "perfScripts/cinebench/cinebench/perf-${name}.csv".toString()
def scenarios = [
    success: "${name}\n123.45\n",
    'missing result': '',
    'wrong label': 'Other\n123.45\n',
    'invalid number': "${name}\ninvalid\n",
    'zero score': "${name}\n0\n",
    'negative score': "${name}\n-1\n",
    'extra rows': "${name}\n123.45\n456.78\n",
    'runner failure': null,
]
scenarios.each { scenario, output ->
    def csv = "${name}\n999\n" // A previous build left a plausible result.
    int runs = 0, clears = 0
    def runnerFailure = new IOException('Runner exited unsuccessfully')
    def binding = new Binding([
        writeFile: { options ->
            assert options.file == resultPath && options.text == ''
            csv = options.text
            clears++
        },
        readFile: { path -> assert path == resultPath; csv },
        error: { message -> throw new IOException(message.toString()) },
        retry: { count, body -> throw new AssertionError('Retries belong to the automation runner') },
    ])
    def pipeline = new GroovyShell(loader, binding).parse(jenkinsfile)
    def failure = null
    try {
        pipeline.runCinebench(name) {
            runs++
            assert csv == '': 'Old benchmark score must be cleared before launch'
            if (scenario == 'runner failure') throw runnerFailure
            csv = output
        }
    } catch (IOException error) {
        failure = error
    }
    assert runs == 1 && clears == 1
    if (scenario == 'success') assert failure == null
    else if (scenario == 'runner failure') assert failure.is(runnerFailure)
    else assert failure?.message == "${name} did not produce a valid performance result"
    println "PASS: ${scenario}"
}
