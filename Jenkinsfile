import groovy.transform.Field

// CPS checkpoints persist these small records across controller restarts.
// Parallel branches own distinct keys and only replace whole completed records.
@Field Map automationRetries = [native: [:], browser: [:], browserPlan: null, errors: [:]]
@Field def automationRetryReporter
@Field def emscriptenScheduler

// Jenkins's CPS execution keeps loaded scripts in a LinkedHashMap. Load both
// helpers before any parallel branches, so a JUnit save cannot race a load.
void initializeAutomationHelpers() {
    automationRetryReporter = load 'tools/jenkins/automation_retry_report.groovy'
    emscriptenScheduler = load 'tools/jenkins/emscripten_automation_scheduler.groovy'
}

void recordNativeRetries(String source, String root, int expectedInvocations = 2) {
    try {
        automationRetries.native[source] = automationRetryReporter.nativeReport(source, root, env.BUILD_TAG, env.NODE_NAME, expectedInvocations)
    } catch (InterruptedException stopped) { throw stopped }
    catch (Exception failure) {
        automationRetries.errors[source] = failure.message
        echo "WARNING: Retry report unavailable for ${source}: ${failure.message}"
    }
}

void recordBrowserRetries(Map task, String worker, String root) {
    try {
        automationRetries.browser[task.id] = automationRetryReporter.browserReport(task, worker, root)
    } catch (InterruptedException stopped) { throw stopped }
    catch (Exception failure) {
        automationRetries.errors["browser/${task.id}".toString()] = failure.message
        echo "WARNING: Retry report unavailable for ${task.id}: ${failure.message}"
    }
}

void publishAutomationRetries() {
    try {
        // Initialization can fail before the first stage completes. The post
        // block runs after parallel stages, so this recovery load cannot race them.
        if (automationRetryReporter == null) {
            if (!fileExists('tools/jenkins/automation_retry_report.groovy')) gitCheckout()
            automationRetryReporter = load 'tools/jenkins/automation_retry_report.groovy'
        }
        automationRetryReporter.publish(automationRetries, ['Linux x64', 'Linux ARM64', 'macOS ARM64',
                                            'Windows Win32', 'Windows Win64', 'Windows Cinebench', 'Windows ARM64'])
    } catch (InterruptedException stopped) { throw stopped }
    catch (Exception failure) {
        // Observability must not hide the original test result or stop publication.
        if (!currentBuild.description) currentBuild.description = "${currentBuild.currentResult} - retry report unavailable"
        echo "WARNING: Could not publish automation retry report: ${failure.message}"
    }
}

// Notes:
// Windows workers: Visual Studio C++ tools for their targets and wget/unzip/java
// in PATH. Packaging reuses the pinned .NET 10 SDK on the worker, downloading it
// into the workspace only when missing, and restores apphost packs from NuGet.org.
// Linux x64 needs Python 3, dpkg-dev, binutils and xz-utils on Debian/Ubuntu.
// Linux ARM64 (Fedora Asahi) needs Python 3 and Podman or Docker usable by the
// Jenkins account. Its executables and .deb are built in Ubuntu 24.04.
// GTK/libadwaita are runtime requirements; packaging does not need their headers.
void gitCheckout() {
    def retryAttempt = 0
    retry(3) {
        if (retryAttempt > 0) {
            sleep(120  * retryAttempt)
        }
        def checkoutVars = checkout scm
        if (checkoutVars.GIT_COMMIT) {
            env.BOXEDWINE_GIT_COMMIT = checkoutVars.GIT_COMMIT
        }
    }
}

void prepareNativeAutomationFilesystem() {
    unstash 'automationRunner'
    // The asset bundle contains no filesystem; download the pinned full ZIP.
    // Keep the checksum-addressed download cache outside the refreshed automation/.
    if (isUnix()) {
        sh 'java -cp bin/BoxedWineRunner.jar boxedwine.org.PrepareFilesystem filesystem.properties ../automation-filesystems fs'
    } else {
        bat 'java -cp bin/BoxedWineRunner.jar boxedwine.org.PrepareFilesystem filesystem.properties ../automation-filesystems fs'
    }
}

void runEmscriptenUnitTest(String testName, String buildDir, String port, String query = '') {
    withEnv([
        "BOXEDWINE_UNIT_TEST_NAME=${testName}",
        "BOXEDWINE_UNIT_TEST_BUILD_DIR=${buildDir}",
        "BOXEDWINE_UNIT_TEST_PORT=${port}",
        "BOXEDWINE_UNIT_TEST_QUERY=${query}"
    ]) {
        sh '''#!/bin/bash
            set -euo pipefail
            source tools/jenkins/emscripten-unit-test-env.sh
            cd project/emscripten

            firefox_profile="$(mktemp -d "$WORKSPACE/.firefox-${BOXEDWINE_UNIT_TEST_BUILD_DIR}.XXXXXX")"
            browser_launcher=''
            cleanup_firefox_profile() {
                if [ -n "$browser_launcher" ]; then
                    rm -f -- "$browser_launcher"
                    browser_launcher=''
                fi
                if [ -z "$firefox_profile" ]; then
                    return 0
                fi

                case "$firefox_profile" in
                    "$WORKSPACE"/.firefox-*)
                        if ! rm -rf -- "$firefox_profile"; then
                            echo "WARNING: Could not remove Firefox profile: $firefox_profile" >&2
                        fi
                        firefox_profile=''
                        ;;
                    *)
                        echo "WARNING: Refusing to remove unexpected Firefox profile path: $firefox_profile" >&2
                        firefox_profile=''
                        ;;
                esac
                return 0
            }
            trap cleanup_firefox_profile EXIT

            # emrun 5.0.7 falls back to pkill firefox if Firefox exits before
            # loading the page. An exec wrapper preserves the launched PID,
            # without enabling that browser-name fallback on a desktop Mac.
            browser_launcher="$(mktemp /tmp/boxedwine-browser.XXXXXX)"
            printf '%s\\n' '#!/bin/bash' 'exec "$BOXEDWINE_FIREFOX" "$@"' > "$browser_launcher"
            chmod 700 "$browser_launcher"

            echo "Running ${BOXEDWINE_UNIT_TEST_NAME}"
            "$BOXEDWINE_FIREFOX" --version
            cd "Build/${BOXEDWINE_UNIT_TEST_BUILD_DIR}"
            # A killed content process can leave Firefox and emrun alive.
            # Bound both missing test output and the total browser runtime.
            emrun --kill-exit \
                --port "$BOXEDWINE_UNIT_TEST_PORT" \
                --silence-timeout 300 \
                --timeout 840 \
                --timeout-returncode 124 \
                --browser="$browser_launcher" \
                --browser-args="--headless --no-remote --profile ${firefox_profile} -url" \
                "boxedwine.html${BOXEDWINE_UNIT_TEST_QUERY:-}" 2>&1 | tee unit-tests.log
            # emrun can return zero when Firefox exits before the test page does.
            if ! grep -Eq '^0 tests FAILED in [0-9]+s$' unit-tests.log; then
                echo 'ERROR: Browser exited without a successful unit-test summary.' >&2
                exit 1
            fi
        '''
    }
}

void buildEmscriptenUnitTest(String target) {
    gitCheckout()
    withEnv(["BOXEDWINE_UNIT_TEST_TARGET=${target}"]) {
        sh '''#!/bin/bash
            set -euo pipefail
            source tools/jenkins/emscripten-unit-test-env.sh
            cd project/emscripten
            node --test testBrowserTestRunner.mjs
            if [ "$BOXEDWINE_UNIT_TEST_TARGET" = test ]; then
                python3 test_test_runner.py -v
            fi
            make clean
            make "$BOXEDWINE_UNIT_TEST_TARGET"
            # emrun owns its isolated browser process. Killing by executable
            # name also terminates unrelated tests and services on the worker.
        '''
    }
}

void buildAndRunEmscriptenUnitTest(String testName, String target, String buildDir, String port) {
    // Each stage owns its checkout even when several targets use the same host.
    ws("${env.WORKSPACE}@${buildDir}") {
        buildEmscriptenUnitTest(target)
        timeout(time: 15, unit: 'MINUTES') {
            runEmscriptenUnitTest(testName, buildDir, port)
        }
    }
}

void buildAndRunShardedEmscriptenUnitTest(String testName, String target, String buildDir, String port, String artifactPrefix) {
    def shardCount = 16
    def stashName = "emscripten-${artifactPrefix}-tests".toString()
    // Release the compiler's executor before queueing the batches. Holding it
    // across parallel would prevent that machine from helping with the tests.
    node('emscripten') {
        ws("${env.WORKSPACE}@${buildDir}") {
            stage("Compile Emscripten ${testName} tests") {
                buildEmscriptenUnitTest(target)
                stash includes: "project/emscripten/Build/${buildDir}/boxedwine.*,tools/jenkins/emscripten-unit-test-env.sh", name: stashName
            }
        }
    }
    def batches = [:]
    for (int index = 0; index < shardCount; ++index) {
        def shard = index
        def name = "${testName} batch ${shard + 1}/${shardCount}".toString()
        batches[name] = {
            node('emscripten') {
                ws("${env.WORKSPACE}@${buildDir}-batch-${shard}") {
                    stage(name) {
                        deleteDir()
                        unstash stashName
                        try {
                            timeout(time: 15, unit: 'MINUTES') {
                                runEmscriptenUnitTest(name, buildDir, port, "?-shard&${shard}&${shardCount}")
                            }
                        } finally {
                            // Unique archive paths preserve logs from every target and worker.
                            dir("project/emscripten/Build/${buildDir}") {
                                sh "mkdir -p results; if [ -f unit-tests.log ]; then mv unit-tests.log results/${artifactPrefix}-${shard}.log; fi"
                                archiveArtifacts artifacts: "results/${artifactPrefix}-${shard}.log", allowEmptyArchive: true
                            }
                        }
                    }
                }
            }
        }
    }
    parallel batches
}

void runWindowsAppAutomation(String target) {
    def executable = [Win32: 'Win32\\Boxedwine.exe', Win64: 'Win64\\Boxedwine_console.exe'][target]
    if (!executable) error("Unsupported Windows automation target: ${target}")
    // A node property selects the recordings for each Windows machine's GPU.
    def profile = env.BOXEDWINE_NATIVE_GRAPHICS_PROFILE?.trim() ?: 'native-intel'
    if (!(profile in ['native-intel', 'native-nvidia'])) {
        error("Unsupported Windows graphics profile: ${profile}")
    }
    echo "Windows app automation graphics profile: ${profile}"
    withEnv(["BOXEDWINE_NATIVE_GRAPHICS_PROFILE=${profile}", "BOXEDWINE_NATIVE_EXECUTABLE=${executable}"]) {
        bat '''
            java -jar bin\\BoxedWineRunner.jar -attempts 3 -graphics-profile "%BOXEDWINE_NATIVE_GRAPHICS_PROFILE%" -user-reg fs/user.reg \"%WORKSPACE%\\automation\\fs\\fs.zip\" \"%WORKSPACE%\\automation\\scripts\" \"%WORKSPACE%\\automation\\Deploy\\%BOXEDWINE_NATIVE_EXECUTABLE%\" -nosound -novideo
        '''
    }
}

void runWindowsAutomation(String target) {
    if (!(target in ['Win32', 'Win64'])) error("Unsupported Windows automation target: ${target}")
    // Separate writable roots and cleanup scope, including when one worker
    // runs both architectures in sequence. ws also sets WORKSPACE for scripts.
    ws("${env.WORKSPACE}@${target}Automation") {
        gitCheckout()
        try {
            powershell '& tools/jenkins/stop-windows-automation.ps1 -RemoveAutomation'
            bat '''
                wget -N --no-if-modified-since -np http://192.168.48.93/automation/automation102.zip
                tar -xf automation102.zip
            '''
            dir('automation') {
                prepareNativeAutomationFilesystem()
                unstash 'windows'
                powershell '& ../tools/jenkins/prepare-windows-desktop.ps1'
                runWindowsAppAutomation(target)
            }
        } finally {
            try { powershell '& tools/jenkins/stop-windows-automation.ps1' }
            finally {
                recordNativeRetries("Windows ${target}", 'automation', 1)
                archiveArtifacts artifacts: 'automation/automation-results/**/*', allowEmptyArchive: true
            }
        }
    }
}

void runCinebench(String name, Closure run) {
    def result = "perfScripts/cinebench/cinebench/perf-${name}.csv"
    // A stale result must not turn a failed run green. The automation runner
    // owns retries and preserves the result of each attempt.
    writeFile file: result, text: ''
    run()
    def rows = readFile(result).trim().readLines()
    // Use numeric helpers included in Jenkins' default sandbox allowlist.
    if (rows.size() != 2 || rows[0] != name || !rows[1].isNumber() || rows[1].toDouble() <= 0) {
        error("${name} did not produce a valid performance result")
    }
}

def runEmscriptenWorker(String action) {
    if (!(action in ['resources', 'prepare', 'case'])) error("Unknown browser worker action: ${action}")
    if (!isUnix()) {
        def options = [script: "& tools/jenkins/run-emscripten-worker.ps1 -Action '${action}'"]
        if (action == 'resources') options.returnStdout = true
        if (action == 'case') options.returnStatus = true
        return powershell(options)
    }
    def commands = [
        resources: '''#!/bin/bash
            set -euo pipefail
            python3 tools/jenkins/emscripten_worker_resources.py --results project/emscripten/automation-results --build "$BUILD_NUMBER"
        ''',
        prepare: '''#!/bin/bash
            set -euo pipefail
            python3 tools/jenkins/run_emscripten_automation.py --reuse-prepared --prepare-only
        ''',
        case: '''#!/bin/bash
            set -euo pipefail
            source tools/jenkins/opengl-automation-env.sh
            python3 tools/jenkins/run_emscripten_automation.py --prepared --retries 3 --target "$BOXEDWINE_AUTOMATION_TARGET" --app "$BOXEDWINE_AUTOMATION_APP" --output "$BOXEDWINE_AUTOMATION_OUTPUT"
        '''
    ]
    def options = [script: commands[action]]
    if (action == 'resources') options.returnStdout = true
    if (action == 'case') options.returnStatus = true
    return sh(options)
}

void runDistributedEmscriptenAutomation() {
    def targets = [st: 'Automation', mt: 'AutomationMultiThreaded',
                   jit: 'AutomationJit', mtjit: 'AutomationMultiThreadedJit']
    def scheduler = emscriptenScheduler
    def queue
    def workerNames = []
    def workerLabel = 'emscripten || emscriptenAutomation'
    // Compile once, then release the executor before reserving the worker pools.
    node('emscripten && linux64') {
        ws("${env.WORKSPACE}@EmscriptenAppBuild") {
            stage('Prepare Emscripten app tests') {
                gitCheckout()
                sh '''#!/bin/bash
                    set -euo pipefail
                    source ~/emsdk/emsdk_env.sh
                    python3 -m unittest discover -s tools/jenkins -p test_emscripten_automation.py -v
                    python3 -m unittest discover -s tools/jenkins -p test_emscripten_worker_resources.py -v
                    node --test tools/jenkins/test_emscripten_automation_client.mjs
                    cd project/emscripten
                    make automation
                    make automationMultiThreaded
                    make automationJit
                    make automationMultiThreadedJit
                '''
                def manifest = readJSON(file: 'tools/jenkins/emscripten-automation.json', returnPojo: true)
                workerNames = nodesByLabel(label: workerLabel, offline: false).toList().sort()
                def byLabel = [(workerLabel): workerNames]
                def eligible = [:]
                manifest.apps.each { app ->
                    def label = manifest.agent_labels?.get(app) ?: workerLabel
                    if (!byLabel.containsKey(label)) {
                        byLabel[label] = nodesByLabel(label: label, offline: false).toList()
                    }
                    eligible[app] = workerNames.findAll { byLabel[label].contains(it) }
                }
                queue = scheduler.createQueue(manifest, eligible)
                automationRetries.browserPlan = queue.pending.collect { [id: it.id, app: it.app, target: it.target] }
                stash name: 'emscripten-app-harness', includes: [
                    'tools/jenkins/run_emscripten_automation.py',
                    'tools/jenkins/emscripten_worker_resources.py',
                    'tools/jenkins/run-emscripten-worker.ps1',
                    'tools/jenkins/windows_process_job.py',
                    'tools/jenkins/emscripten-automation-client.js',
                    'tools/jenkins/emscripten-automation.json',
                    'tools/jenkins/opengl-automation-env.sh',
                    'tools/automation/BoxedWineRunner/filesystem.properties',
                    'tools/testing/wine/wineGraphicsBrowser.py',
                    'tools/buildWine/webgl_build_identity.py'
                ].join(',')
                targets.each { target, buildDir ->
                    def runtime = "project/emscripten/Build/${buildDir}"
                    stash name: "emscripten-app-${target}",
                          includes: "${runtime}/boxedwine*.js,${runtime}/boxedwine.wasm,${runtime}/boxedwine.html,${runtime}/boxedwine.css,${runtime}/fsfs.js"
                }
            }
        }
    }
    def workers = [:]
    workerNames.eachWithIndex { nodeName, index ->
        def worker = nodeName.toString()
        def workerIndex = index
        workers[worker] = {
            // One reservation owns every browser on this machine. Cinebench
            // and other Jenkins tasks still require its single executor.
            catchError(buildResult: 'FAILURE', stageResult: 'FAILURE', catchInterruptions: false) {
                node(worker) {
                    // Other workers can drain the queue while this executor is busy.
                    if (!scheduler.hasPendingCase(queue, worker)) return
                    ws("${env.WORKSPACE}@EmscriptenApps") {
                        def resources
                        def enoughSpace
                        stage("Prepare browser worker ${worker}") {
                            unstash 'emscripten-app-harness'
                            targets.each { target, buildDir -> unstash "emscripten-app-${target}" }
                            resources = readJSON(returnPojo: true, text: runEmscriptenWorker('resources'))
                            def resourceFile = "project/emscripten/automation-results/${env.BUILD_NUMBER}/workers/${workerIndex}/resources.json"
                            writeJSON file: resourceFile, json: [node: worker, resources: resources], pretty: 2
                            archiveArtifacts artifacts: resourceFile
                            enoughSpace = resources.disk_free_bytes >= resources.cache_growth_bytes
                            if (!enoughSpace) {
                                echo "Insufficient disk space on ${worker}: ${resources.disk_free_bytes} bytes free, estimated cache growth ${resources.cache_growth_bytes} bytes. Leaving cases queued for other workers."
                                return
                            }
                            // Complete shared cache writes before any slot starts.
                            runEmscriptenWorker('prepare')
                            scheduler.registerWorker(queue, worker, resources)
                            echo "Running ${resources.slots} browser slots on ${worker} (CPU limit ${resources.cpu_limit}, RAM limit ${resources.ram_limit})"
                        }
                        if (!enoughSpace) return
                        def slots = [:]
                        for (int slot = 0; slot < (resources.slots as int); ++slot) {
                            def slotIndex = slot
                            slots["${worker} browser ${slotIndex + 1}".toString()] = {
                                while (true) {
                                    def lease
                                    waitUntil(initialRecurrencePeriod: 1000, quiet: true) {
                                        lease = scheduler.claimCase(queue, worker)
                                        return lease.status != 'wait'
                                    }
                                    if (lease.status == 'done') break
                                    def task = lease.task
                                    def results = "project/emscripten/automation-results/${env.BUILD_NUMBER}/${task.target}/${task.app}".toString()
                                    try {
                                        stage("Emscripten ${task.target} / ${task.app}") {
                                            catchError(buildResult: 'FAILURE', stageResult: 'FAILURE', catchInterruptions: false) {
                                                echo "Running ${task.id} on ${worker}, estimated ${lease.estimatedSeconds} seconds"
                                                dir(results) { deleteDir() }
                                                def interruption = null
                                                try {
                                                    withEnv([
                                                        "BOXEDWINE_AUTOMATION_TARGET=${task.target}",
                                                        "BOXEDWINE_AUTOMATION_APP=${task.app}",
                                                        "BOXEDWINE_AUTOMATION_OUTPUT=${results}"
                                                    ]) {
                                                        timeout(time: 150, unit: 'MINUTES') {
                                                            def status = runEmscriptenWorker('case')
                                                            // A stopped durable shell can report its signal exit
                                                            // instead of throwing Pipeline's interruption exception.
                                                            if (status in [130, 143, -1073741510]) { // Windows STATUS_CONTROL_C_EXIT
                                                                scheduler.cancelQueue(queue)
                                                                error("Browser automation interrupted (exit ${status})")
                                                            }
                                                            if (status != 0) error("Browser automation failed (exit ${status})")
                                                        }
                                                    }
                                                } catch (InterruptedException stopped) {
                                                    interruption = stopped
                                                    scheduler.cancelQueue(queue)
                                                    throw stopped
                                                } finally {
                                                    try {
                                                        recordBrowserRetries(task, worker, results)
                                                        archiveArtifacts artifacts: "${results}/**/*", allowEmptyArchive: true
                                                        junit testResults: "${results}/junit.xml", allowEmptyResults: true
                                                    } catch (Exception reportFailure) {
                                                        // Keep an abort from becoming a catchable reporting error.
                                                        if (interruption != null) throw interruption
                                                        throw reportFailure
                                                    }
                                                }
                                            }
                                        }
                                    } finally {
                                        scheduler.finishCase(queue, worker, task.id)
                                    }
                                }
                            }
                        }
                        parallel slots
                    }
                }
            }
        }
    }
    parallel workers
    if (queue.cancelled) error('Browser automation was interrupted; remaining cases were not started')
    // A worker setup failure must not silently drop tests restricted to it.
    if (queue.pending || queue.running) {
        error("Browser cases were not completed: ${queue.pending.collect { it.id } + queue.running.keySet()}")
    }
}


void publishGithubBuildStatus(String state, String description) {
    def commit = env.GIT_COMMIT ?: env.BOXEDWINE_GIT_COMMIT
    if (!commit) {
        echo 'GIT_COMMIT and BOXEDWINE_GIT_COMMIT are not set; skipping GitHub build status update.'
        return
    }

    catchError(buildResult: 'SUCCESS', stageResult: 'UNSTABLE') {
        withCredentials([usernamePassword(credentialsId: '2f2698c7-8fb4-4eb7-9cde-d048228a04ae', usernameVariable: 'GITHUB_USER', passwordVariable: 'GITHUB_TOKEN')]) {
            withEnv([
                "GITHUB_STATUS_COMMIT=${commit}",
                "GITHUB_STATUS_STATE=${state}",
                "GITHUB_STATUS_DESCRIPTION=${description}",
                "GITHUB_STATUS_CONTEXT=${env.GITHUB_STATUS_CONTEXT ?: 'jenkins/automation'}",
                "GITHUB_STATUS_TARGET_URL=${env.GITHUB_STATUS_TARGET_URL ?: 'https://boxedwine.org/builds/'}"
            ]) {
                sh '''#!/bin/bash
                    python3 - <<'PY'
import json
import os
import urllib.request

token = os.environ["GITHUB_TOKEN"]
commit = os.environ["GITHUB_STATUS_COMMIT"]
payload = json.dumps({
    "state": os.environ["GITHUB_STATUS_STATE"],
    "target_url": os.environ["GITHUB_STATUS_TARGET_URL"],
    "description": os.environ["GITHUB_STATUS_DESCRIPTION"],
    "context": os.environ["GITHUB_STATUS_CONTEXT"],
}).encode("utf-8")

request = urllib.request.Request(
    f"https://api.github.com/repos/danoon2/Boxedwine/statuses/{commit}",
    data=payload,
    headers={
        "Accept": "application/vnd.github+json",
        "Authorization": f"Bearer {token}",
        "Content-Type": "application/json",
        "User-Agent": "boxedwine-jenkins",
        "X-GitHub-Api-Version": "2022-11-28",
    },
    method="POST",
)

with urllib.request.urlopen(request, timeout=30) as response:
    print(f"Updated GitHub status: {response.status}")
PY
                '''
            }
        }
    }
}

void prepareBuildSiteArtifacts() {
    dir("project/linux") {
        sh '''#!/bin/bash
            rm -rf Deploy
        '''
        unstash "web"
        unstash "linux64"
        unstash "macArmv8"
        unstash "linuxArm64"
        unstash "windows"
        unstash "windowsARM64"
        dir('Deploy') {
            sh '''
            cat > readme.txt <<'README'
Windows: extract the ZIP, then open Boxedwine.exe in the folder for your PC.
Win64: x64 native Windows UI; requires .NET 10 Desktop Runtime for Windows x64.
WinARM64: ARM64 native Windows UI; requires .NET 10 Desktop Runtime for Windows Arm64.
Win32: existing 32-bit frontend.
If .NET is missing, Boxedwine.exe offers to open Microsoft's download page.
Install the matching Desktop Runtime, then open Boxedwine.exe again:
https://dotnet.microsoft.com/en-us/download/dotnet/10.0
The SDK is not required. The plain .NET Runtime alone does not include WPF.
Boxedwine_console.exe in each Windows folder is the command-line/automation build.
The console builds and Win32 frontend do not require .NET.
The Runtime folder in Win64/WinARM64 contains the emulator; keep it with the other files.
Wine packages are downloaded when selected in Boxedwine.
Linux: each Linux/x64 or Linux/arm64 folder contains a .deb and a portable folder.
Debian/Ubuntu/Mint: install the matching .deb with sudo apt install ./boxedwine_*.deb
Debian calls x64 amd64. The .deb installs the menu entry, UI, and boxedwine command.
Alternatively, open portable/boxedwine-ui; keep the portable folder together.
arm64 is also called aarch64 by Linux tools.
The Linux UI requires Python 3 with PyGObject, GTK 4.14+, and libadwaita 1.5+.
Use Debian 13+, Ubuntu 24.04+, Mint 22+, or a supported Fedora with those libraries.
Debian/Ubuntu/Mint dependencies: python3-gi gir1.2-gtk-4.0 gir1.2-adw-1
Fedora dependencies: python3-gobject gtk4 libadwaita
Keep Runtime and ui alongside boxedwine-ui; the launcher finds its engine automatically.
portable/CommandLine/boxedwine in each Linux architecture folder is the standalone app.
The command-line app does not require Python, GTK, or libadwaita.
See each portable folder's README.md for full dependencies and installation options.
Mac builds are included under Mac/.
README
            zip -r build-$BUILD_NUMBER.zip *
            '''
            archiveArtifacts artifacts: "build-${env.BUILD_NUMBER}.zip, Linux/*/*.deb", fingerprint: true, allowEmptyArchive: true
        }
    }
}

void publishBuildSite() {
    // Post actions can land on a worker without the earlier stage's checkout.
    if (!fileExists('tools/jenkins/publish-build-site.sh')) {
        gitCheckout()
    }
    // A test/compile failure may leave no stashes at all. Packaging failures
    // also become failed builds, but must still reach the log publisher.
    if (currentBuild.currentResult == 'SUCCESS') {
        catchError(buildResult: 'FAILURE', stageResult: 'FAILURE') {
            prepareBuildSiteArtifacts()
        }
    }
    withFolderProperties {
        if (!env.BUILD_SITE_REMOTE) {
            echo 'BUILD_SITE_REMOTE is not set; skipping static build site publish.'
            return
        }
        def logFile = ''
        if (currentBuild.currentResult != 'SUCCESS') {
            logFile = "${env.WORKSPACE}/build-site-console-${env.BUILD_NUMBER}.log"
            // Token Macro is already installed with email-ext. Unlike rawBuild,
            // this Pipeline step needs no script approvals or API credentials.
            // Capture all lines, including errors caught during packaging.
            writeFile file: logFile, encoding: 'UTF-8',
                text: "Build result: ${currentBuild.currentResult}\n\n" +
                    tm('${BUILD_LOG, maxLines=2147483647, escapeHtml=false}')
        }
        withEnv([
            "BUILD_RESULT=${currentBuild.currentResult}",
            "GIT_COMMIT=${env.GIT_COMMIT ?: env.BOXEDWINE_GIT_COMMIT ?: ''}",
            "BUILD_SITE_ARTIFACT=${env.WORKSPACE}/project/linux/Deploy/build-${env.BUILD_NUMBER}.zip",
            "BUILD_SITE_LOG=${logFile}"
        ]) {
            sh 'bash "$WORKSPACE/tools/jenkins/publish-build-site.sh"'
        }
    }
}

pipeline {
    agent none
    options { 
        skipDefaultCheckout(true)
        // emscripten unit tests require this
        disableConcurrentBuilds()
    }
    stages {
        stage ('GitHub Status') {
            agent {
                label "linux64"
            }
            steps {
                script {
                    gitCheckout()
                    initializeAutomationHelpers()
                    publishGithubBuildStatus('pending', 'Boxedwine build running')
                }
            }
        }
        stage ('Test') {
            parallel {
                stage ('Test automation runner') {
                    agent {
                        label "linux64"
                    }
                    steps {
                        script {
                            gitCheckout()
                        }
                        sh 'java tools/automation/BoxedWineRunner/Build.java tools/automation/BoxedWineRunner automation-runner/bin/BoxedWineRunner.jar --test'
                        script {
                            writeFile file: 'automation-runner/filesystem.properties', text: readFile('tools/automation/BoxedWineRunner/filesystem.properties')
                            writeFile file: 'automation-runner/opengl-automation-env.sh', text: readFile('tools/jenkins/opengl-automation-env.sh')
                        }
                        dir('automation-runner') {
                            stash includes: 'bin/BoxedWineRunner.jar,filesystem.properties,opengl-automation-env.sh', name: 'automationRunner'
                        }
                    }
                }
                stage ('Test Emscripten ST') {
                    agent {
                        label "emscripten"
                    }
                    steps {
                        script {
                            buildAndRunEmscriptenUnitTest('Emscripten ST unit tests', 'test', 'Test', '6921')
                        }
                    }
                }
                stage ('Test Emscripten ST JIT') {
                    agent none
                    steps {
                        script {
                            buildAndRunShardedEmscriptenUnitTest('ST JIT', 'testJit', 'TestJit', '6922', 'st-jit')
                        }
                    }
                }
                stage ('Test Emscripten MT JIT') {
                    agent none
                    steps {
                        script {
                            buildAndRunShardedEmscriptenUnitTest('MT JIT', 'testMultiThreadedJit', 'TestMultiThreadedJit', '6923', 'mt-jit')
                        }
                    }
                }
                stage ('Test Linux (x64)') {
                    agent {
                        label "linux64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/linux") {
                            sh '''#!/bin/bash
                                make clean
                                make test || exit
                                ./Build/Test/boxedwine || exit
                            '''
                        }
                    }
                }
                stage ('Test Mac (ARMv8)') {
                    agent {
                        label "macArmv8"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        sh '''#!/bin/bash
                            cd project/mac-xcode
                            /bin/bash buildTest.sh || exit
                            bin/BoxedwineTest.app/Contents/MacOS/BoxedwineTest
                        '''
                    }
                }
                stage ('Test Linux (arm64)') {
                    agent {
                        label "linuxArm64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/linux") {
                            sh '''#!/bin/bash
                                make clean
                                make test || exit
                                ./Build/Test/boxedwine || exit
                            '''
                        }
                    }
                }
                stage ('Test Windows') {
                    agent {
                        label "windows"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        powershell '& ./tools/jenkins/test-prepare-windows-desktop.ps1'
                        powershell '& ./tools/jenkins/test-stop-windows-automation.ps1'
                        bat "\"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\MSBuild\\Current\\Bin\\msbuild\" \"project/msvc/BoxedWine/BoxedWine.sln\" /p:Configuration=Test;Platform=win32"
                        bat "project\\msvc\\BoxedWine\\Test\\BoxedWine.exe"
                        bat "\"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\MSBuild\\Current\\Bin\\msbuild\" \"project/msvc/BoxedWine/BoxedWine.sln\" /p:Configuration=Test;Platform=x64"
                        bat "project\\msvc\\BoxedWine\\x64\\Test\\BoxedWine.exe"
                    }
                }
                stage ('Test Windows ARM64') {
                    agent {
                        label "windowsARM64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        powershell '& ./tools/jenkins/test-prepare-windows-desktop.ps1'
                        powershell '& ./tools/jenkins/test-stop-windows-automation.ps1'
                        bat "msbuild \"project/msvc/BoxedWine/BoxedWine.sln\" /p:Configuration=Test;Platform=ARM64"
                        bat "project\\msvc\\BoxedWine\\ARM64\\Test\\BoxedWine.exe"
                    }
                }  
            }
        }
        stage ('Build') {
            parallel {
                stage ('Build Emscripten') {
                    agent {
                        // Packaging uses /var/www/buildfiles on the Linux x64 worker.
                        label "emscripten && linux64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/emscripten") {
                            sh '''#!/bin/bash
                                source ~/emsdk/emsdk_env.sh
                                set -e
                                set -x
                                rm -rf Deploy
                                make clean

                                build_web_target() {
                                    local make_target="$1"
                                    local build_dir="$2"
                                    local deploy_name="$3"
                                    local deploy_dir="Deploy/Web/${deploy_name}"

                                    make "${make_target}"
                                    if [ ! -f "${build_dir}/boxedwine.wasm" ]
                                    then
                                        echo "${build_dir}/boxedwine.wasm DOES NOT exist."
                                        exit 999
                                    fi

                                    mkdir -p "${deploy_dir}"
                                    cp "${build_dir}/boxedwine.html" "${deploy_dir}"
                                    cp boxedwine.css "${deploy_dir}"
                                    cp boxedwine-shell.js "${deploy_dir}"
                                    cp "${build_dir}/boxedwine.js" "${deploy_dir}"
                                    cp "${build_dir}/boxedwine.wasm" "${deploy_dir}"
                                }

                                build_web_target release Build/Release SingleThreaded
                                build_web_target multiThreaded Build/MultiThreaded MultiThreaded
                                build_web_target jit Build/Jit SingleThreadedJit
                                build_web_target multiThreadedJit Build/MultiThreadedJit MultiThreadedJit
                                cp /var/www/buildfiles/* "Deploy/Web/"
                            ''' 
                        }
                        dir("project/emscripten") {
                            stash includes: 'Deploy/Web/**', name: 'web'                            
                        }
                    }
                } 
                stage ('Build Linux (x64)') {
                    agent {
                        label "linux64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/linux") {
                            sh '''#!/bin/bash
                                set -euo pipefail
                                make clean
                                make release
                                make native-runtime JOBS=8
                                make test-ui
                                python3 ui/build.py --console Build/Release/boxedwine
                                mkdir -p Build/Deploy/Linux/x64/portable
                                cp -a Build/NativeUI/. Build/Deploy/Linux/x64/portable/
                                python3 package_deb.py --architecture amd64 --revision "0~ci${BUILD_NUMBER}" --output Build/Deploy/Linux/x64
                            '''
                        }
                        
                        dir("project/linux/Build") {
                            stash includes: 'Deploy/Linux/x64/**', name: 'linux64'
                        }
                    }
                }
                stage ('Build Mac (ARMv8)') {
                    agent {
                        label "macArmv8"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/mac-xcode") {
                            sh '''#!/bin/bash
                                set -euo pipefail
                                : "${BOXEDWINE_SIGN_NAME:?Set the Developer ID Application signing identity}"
                                : "${BOXEDWINE_KEYCHAIN_PROFILE:?Set the notarization keychain profile}"
                                if [ "$BOXEDWINE_SIGN_NAME" = - ]; then
                                    echo "Jenkins requires Developer ID signing, not ad-hoc signing." >&2
                                    exit 1
                                fi
                                mkdir -p Deploy/Mac
                                rm -f Deploy/Mac/Boxedwine.zip bin/BoxedwineUpload.zip bin/Boxedwine.zip
                                rm -f bin/native-build-audit.json bin/native-signing-audit.json bin/notary-result.json
                                /bin/sh buildRelease.sh
                                /bin/sh signNative.sh bin/Boxedwine.app "$BOXEDWINE_SIGN_NAME"
                                cd bin
                                /usr/bin/ditto -c -k --sequesterRsrc --keepParent "Boxedwine.app" "BoxedwineUpload.zip"
                                xcrun notarytool submit BoxedwineUpload.zip --keychain-profile "$BOXEDWINE_KEYCHAIN_PROFILE" --wait --output-format json > notary-result.json
                                /usr/bin/python3 -c 'import json, sys; result = json.load(open("notary-result.json")); print("Notarization:", result.get("id"), result.get("status")); sys.exit(0 if result.get("status") == "Accepted" else 1)'
                                xcrun stapler staple -v Boxedwine.app
                                xcrun stapler validate Boxedwine.app
                                /usr/bin/codesign --verify --deep --strict Boxedwine.app
                                rm BoxedwineUpload.zip
                                /usr/bin/ditto -c -k --sequesterRsrc --keepParent "Boxedwine.app" "Boxedwine.zip"
                                cd ..
                                mv bin/Boxedwine.zip Deploy/Mac/
                            '''
                        }
                        dir("project/mac-xcode") {
                            stash includes: 'Deploy/Mac/**', name: 'macArmv8'                            
                        }
                    }
                    post {
                        always {
                            archiveArtifacts artifacts: 'project/mac-xcode/bin/native-build-audit.json,project/mac-xcode/bin/native-signing-audit.json,project/mac-xcode/bin/notary-result.json', allowEmptyArchive: true
                        }
                    }
                }
                stage ('Build Linux (arm64)') {
                    agent {
                        label "linuxArm64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        dir("project/linux") {
                            sh '''#!/bin/bash
                                set -euo pipefail
                                python3 build_deb_container.py --architecture arm64 --revision "0~ci${BUILD_NUMBER}" --jobs 8
                            '''
                        }
                        dir("project/linux/Build") {
                            stash includes: 'Deploy/Linux/arm64/**', name: 'linuxArm64'
                        }
                    }
                }
                stage ('Build Windows') {
                    agent {
                        label "windows"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        powershell '''
                            $ErrorActionPreference = 'Stop'
                            & ./tools/jenkins/build-windows.ps1 -Platform Win32
                            & ./tools/jenkins/build-windows.ps1 -Platform x64
                        '''
                        dir("project/msvc") {
                            stash includes: 'Deploy/Win32/**,Deploy/Win64/**', name: 'windows'
                        }
                    }
                } 
                stage ('Build Windows ARM64') {
                    agent {
                        label "windowsARM64"
                    }
                    steps {
                        script { 
                            gitCheckout() 
                        }
                        powershell '''
                            $ErrorActionPreference = 'Stop'
                            & ./tools/jenkins/build-windows.ps1 -Platform ARM64
                        '''
                        dir("project/msvc") {
                            stash includes: 'Deploy/WinARM64/**', name: 'windowsARM64'
                        }
                    }
                } 
            }
        }
        stage ('Automation') {
            parallel {
                stage ('Emscripten App Automation') {
                    agent none
                    steps {
                        script {
                            runDistributedEmscriptenAutomation()
                        }
                    }
                }
                stage ('Linux (x64) Automation') {
                    agent {
                        label "linux64"
                    }
                    steps {
                        dir("project/linux") {                                                        
                            sh '''#!/bin/bash
                                wget -N --no-if-modified-since -np http://192.168.48.93/automation/automation102.zip
                                rm -rf automation
                                unzip automation102.zip
                            '''
                        }
                        dir("project/linux/automation") {
                            unstash "linux64"
                            script { prepareNativeAutomationFilesystem() }
                            sh '''#!/bin/bash
                                killall -9 boxedwine || true
                            '''
                            sh '''#!/bin/bash
                                source ./opengl-automation-env.sh
                                java -jar bin/BoxedWineRunner.jar -attempts 3 -graphics-profile native-mesa,native-intel -user-reg fs/user.reg \"$WORKSPACE/project/linux/automation/fs/fs.zip\" \"$WORKSPACE/project/linux/automation/scripts/" \"$WORKSPACE/project/linux/automation/Deploy/Linux/x64/portable/CommandLine/boxedwine\" -nosound -novideo
                            '''
                            runCinebench('Cinebench-Linux-x64') {
                                sh '''#!/bin/bash
                                    source ./opengl-automation-env.sh
                                    java -jar bin/BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-Linux-x64\" \"$WORKSPACE/project/linux/automation/fs/fs.zip\" \"$WORKSPACE/project/linux/automation/perfScripts/cinebench/" \"$WORKSPACE/project/linux/automation/Deploy/Linux/x64/portable/CommandLine/boxedwine\" -nosound -novideo
                                '''
                            }
                            stash includes: 'perfScripts/cinebench/cinebench/perf-Cinebench-Linux-x64.csv', name: 'linux64Perf'
                        }                        
                    }
                    post {
                        always {
                            script { recordNativeRetries('Linux x64', 'project/linux/automation') }
                            archiveArtifacts artifacts: 'project/linux/automation/automation-results/**/*', allowEmptyArchive: true
                        }
                    }
                }
                stage ('Mac Automation (ARMv8)') {
                    agent {
                        // The native Metal 3DMark references match the M4. The M4 Max
                        // produces repeatable pixel differences with the same recordings.
                        label 'macArmv8 && "Mac M4"'
                    }
                    steps {
                        // The test and package stages can run on another Mac.
                        script {
                            gitCheckout()
                        }
                        dir("project/mac-xcode") {
                            sh '''#!/bin/bash
                                curl -z automation102.zip http://192.168.48.93/automation/automation102.zip --output automation102.zip
                                rm -rf automation
                                unzip automation102.zip

                                rm -rf bin/BoxedwineAutomation.app
                                /bin/bash buildAutomation.sh
                                if [ ! -d "bin/BoxedwineAutomation.app" ] 
                                then
                                    echo "bin/BoxedwineAutomation.app DOES NOT exists."
                                    exit 999
                                fi
                            '''
                        }
                        
                        dir("project/mac-xcode/automation") {
                            script { prepareNativeAutomationFilesystem() }
                            sh '''#!/bin/bash
                                java -jar bin/BoxedWineRunner.jar -attempts 3 -exclusive-tests f22 -graphics-profile native-metal,native-asahi -user-reg fs/user.reg \"$WORKSPACE/project/mac-xcode/automation/fs/fs.zip\" \"$WORKSPACE/project/mac-xcode/automation/scripts/" \"$WORKSPACE/project/mac-xcode/bin/BoxedwineAutomation.app/Contents/MacOS/BoxedwineAutomation\" -nosound -novideo || exit 1
                            '''
                            runCinebench('Cinebench-MacOSX') {
                                sh '''#!/bin/bash    
                                    java -jar bin/BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-MacOSX\" \"$WORKSPACE/project/mac-xcode/automation/fs/fs.zip\" \"$WORKSPACE/project/mac-xcode/automation/perfScripts/cinebench/" \"$WORKSPACE/project/mac-xcode/bin/BoxedwineAutomation.app/Contents/MacOS/BoxedwineAutomation\" -nosound -novideo || exit 1
                                '''
                            }
                            stash includes: 'perfScripts/cinebench/cinebench/perf-Cinebench-MacOSX.csv', name: 'macArmv8Perf'
                        }                        
                    }
                    post {
                        always {
                            script { recordNativeRetries('macOS ARM64', 'project/mac-xcode/automation') }
                            archiveArtifacts artifacts: 'project/mac-xcode/automation/automation-results/**/*', allowEmptyArchive: true
                        }
                    }
                }
                stage ('Linux (arm64) Automation') {
                    agent {
                        label "linuxArm64"
                    }
                    steps {
                        dir("project/linux") {
                            sh '''#!/bin/bash
                                wget -N --no-if-modified-since -np http://192.168.48.93/automation/automation102.zip
                                rm -rf automation
                                unzip automation102.zip
                            '''
                        }
                        dir("project/linux/automation") {
                            unstash "linuxArm64"
                            script { prepareNativeAutomationFilesystem() }
                            sh '''#!/bin/bash
                                killall -9 boxedwine || true
                            '''
                            sh '''#!/bin/bash
                                source ./opengl-automation-env.sh
                                java -jar bin/BoxedWineRunner.jar -attempts 3 -exclusive-tests 3dmark06 -graphics-profile native-asahi -user-reg fs/user.reg \"$WORKSPACE/project/linux/automation/fs/fs.zip\" \"$WORKSPACE/project/linux/automation/scripts/" \"$WORKSPACE/project/linux/automation/Deploy/Linux/arm64/portable/CommandLine/boxedwine\" -nosound -novideo || exit 1
                            '''
                            runCinebench('Cinebench-Linux-Arm64') {
                                sh '''#!/bin/bash
                                    source ./opengl-automation-env.sh
                                    java -jar bin/BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-Linux-Arm64\" \"$WORKSPACE/project/linux/automation/fs/fs.zip\" \"$WORKSPACE/project/linux/automation/perfScripts/cinebench/" \"$WORKSPACE/project/linux/automation/Deploy/Linux/arm64/portable/CommandLine/boxedwine\" -nosound -novideo || exit 1
                                '''
                            }
                            stash includes: 'perfScripts/cinebench/cinebench/perf-Cinebench-Linux-Arm64.csv', name: 'linuxArm64Perf'
                        }                        
                    }
                    post {
                        always {
                            script { recordNativeRetries('Linux ARM64', 'project/linux/automation') }
                            archiveArtifacts artifacts: 'project/linux/automation/automation-results/**/*', allowEmptyArchive: true
                        }
                    }
                }
                stage ('Windows Win32 Automation') {
                    agent {
                        label "windows"
                    }
                    steps {
                        script { runWindowsAutomation('Win32') }
                    }
                }
                stage ('Windows Win64 Automation') {
                    agent {
                        label "windows"
                    }
                    steps {
                        script { runWindowsAutomation('Win64') }
                    }
                }
                stage ('Windows Cinebench') {
                    agent {
                        label "windowsPerformance"
                    }
                    steps {
                        script { gitCheckout() }
                        powershell '& tools/jenkins/stop-windows-automation.ps1 -RemoveAutomation'
                        bat '''
                            wget -N --no-if-modified-since -np http://192.168.48.93/automation/automation102.zip
                            tar -xf automation102.zip
                        '''
                        dir("automation") {
                            script { prepareNativeAutomationFilesystem() }
                            unstash "windows"
                            powershell '& ../tools/jenkins/prepare-windows-desktop.ps1'
                            runCinebench('Cinebench-Win32') {
                                bat '''
                                    java -jar bin\\BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-Win32\" \"%WORKSPACE%\\automation\\fs\\fs.zip\" \"%WORKSPACE%\\automation\\perfScripts\\cinebench\" \"%WORKSPACE%\\automation\\Deploy\\Win32\\Boxedwine.exe\" -nosound -novideo
                                '''
                            }
                            runCinebench('Cinebench-Win64') {
                                bat '''
                                    java -jar bin\\BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-Win64\" \"%WORKSPACE%\\automation\\fs\\fs.zip\" \"%WORKSPACE%\\automation\\perfScripts\\cinebench\" \"%WORKSPACE%\\automation\\Deploy\\Win64\\Boxedwine_console.exe\" -nosound -novideo
                                '''
                            }
                            stash includes: 'perfScripts/cinebench/cinebench/perf*.csv', name: 'windowsPerf'
                        }
                    }
                    post {
                        always {
                            script {
                                try { powershell '& tools/jenkins/stop-windows-automation.ps1' }
                                finally {
                                    recordNativeRetries('Windows Cinebench', 'automation')
                                    archiveArtifacts artifacts: 'automation/automation-results/**/*', allowEmptyArchive: true
                                }
                            }
                        }
                    }
                }
                stage ('Windows ARM64 Automation') {
                    agent {
                        label "windowsARM64"
                    }
                    steps {
                        powershell '& tools/jenkins/stop-windows-automation.ps1 -RemoveAutomation'
                        bat '''
                            wget -N --no-if-modified-since -np http://192.168.48.93/automation/automation102.zip
                            tar -xf automation102.zip
                        '''
                        dir("automation") {
                            script { prepareNativeAutomationFilesystem() }
                            unstash "windowsARM64"
                            powershell '& ../tools/jenkins/prepare-windows-desktop.ps1'
                            runCinebench('Cinebench-WinArm64') {
                                bat '''
                                    java -jar bin\\BoxedWineRunner.jar -attempts 3 -user-reg fs/user.reg -name \"Cinebench-WinArm64\" \"%WORKSPACE%\\automation\\fs\\fs.zip\" \"%WORKSPACE%\\automation\\perfScripts\\cinebench\" \"%WORKSPACE%\\automation\\Deploy\\WinARM64\\Boxedwine_console.exe\" -nosound -novideo
                                '''
                            }
                            bat '''
                                java -jar bin\\BoxedWineRunner.jar -attempts 3 -exclusive-tests forcecommander -graphics-profile native-adreno -user-reg fs/user.reg \"%WORKSPACE%\\automation\\fs\\fs.zip\" \"%WORKSPACE%\\automation\\scripts\" \"%WORKSPACE%\\automation\\Deploy\\WinARM64\\Boxedwine_console.exe\" -nosound -novideo
                            '''
                            stash includes: 'perfScripts/cinebench/cinebench/perf-Cinebench-WinArm64.csv', name: 'windowsARM64Perf'
                        }                        
                    }                   
                    post {
                        always {
                            script {
                                try { powershell '& tools/jenkins/stop-windows-automation.ps1' }
                                finally {
                                    recordNativeRetries('Windows ARM64', 'automation')
                                    archiveArtifacts artifacts: 'automation/automation-results/**/*', allowEmptyArchive: true
                                }
                            }
                        }
                    }
                }
            }
        }
        stage ('Performance') {
            agent {
                label "linux64"
            }
            steps {
                script {
                    dir("automation") {
                        unstash "windowsARM64Perf"
                        unstash "windowsPerf"
                        unstash "linuxArm64Perf"
                        unstash "linux64Perf"
                        unstash "macArmv8Perf"
                        def csvWinArm64 = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-WinArm64.csv'
                        def csvWin64 = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-Win64.csv'
                        def csvWin32 = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-Win32.csv'
                        def csvLinuxArm64 = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-Linux-Arm64.csv'
                        def csvMac = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-MacOSX.csv'
                        def csvLinux64 = readCSV file: 'perfScripts/cinebench/cinebench/perf-Cinebench-Linux-x64.csv'

                        def records = [['Win32', 'Win64', 'WinArm64', 'Linux64', 'LinuxArm64', 'Mac'], [csvWin32[1][0], csvWin64[1][0], csvWinArm64[1][0], csvLinux64[1][0], csvLinuxArm64[1][0], csvMac[1][0]]]
                        writeCSV file: 'cinebench.csv', records: records
                    }
                }
                plot csvFileName: 'plot.csv', csvSeries: [[displayTableFlag: false, exclusionValues: '', file: 'automation/cinebench.csv', inclusionFlag: 'OFF', url: '']], group: 'Performance', style: 'line', title: 'Cinebench 11.5'
            }
        }
    }    
    post {
        always {
            node('linux64') {
                script {
                    try { publishBuildSite() }
                    finally { publishAutomationRetries() }
                }
            }
        }
        changed {
            script {
                if ("${env.BRANCH_NAME}" == 'master') {
                    emailext subject: '$DEFAULT_SUBJECT',
                        body: '$DEFAULT_CONTENT',
                        recipientProviders: [
                            [$class: 'CulpritsRecipientProvider'],
                            [$class: 'DevelopersRecipientProvider'],
                            [$class: 'RequesterRecipientProvider']
                        ], 
                        replyTo: '$DEFAULT_REPLYTO',
                        to: '$DEFAULT_RECIPIENTS'
                }
            }
        }
        success {
            script {
                node('linux64') {
                    publishGithubBuildStatus('success', 'Boxedwine build passed')
                }
                emailext subject: '$DEFAULT_SUBJECT',
                    body: '$DEFAULT_CONTENT',
                    recipientProviders: [
                        [$class: 'CulpritsRecipientProvider'],
                        [$class: 'RequesterRecipientProvider']
                    ], 
                    replyTo: '$DEFAULT_REPLYTO'
            }
        }
        failure {
            script {
                node('linux64') {
                    publishGithubBuildStatus('failure', 'Boxedwine build failed')
                }
                emailext subject: '$DEFAULT_SUBJECT',
                    body: '$DEFAULT_CONTENT',
                    recipientProviders: [
                        [$class: 'CulpritsRecipientProvider'],
                        [$class: 'RequesterRecipientProvider']
                    ], 
                    replyTo: '$DEFAULT_REPLYTO'
            }
        }
        unstable {
            script {
                node('linux64') {
                    publishGithubBuildStatus('failure', 'Boxedwine build unstable')
                }
            }
        }
        aborted {
            script {
                node('linux64') {
                    publishGithubBuildStatus('error', 'Boxedwine build aborted')
                }
            }
        }
    }
}
