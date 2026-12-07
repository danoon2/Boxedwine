param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('resources', 'prepare', 'case')]
    [string]$Action
)

$ErrorActionPreference = 'Stop'
# A node property can select a stable installation without changing global PATH
# or depending on the interactive user's Microsoft Store Python aliases.
$python = if ($env:BOXEDWINE_PYTHON) { $env:BOXEDWINE_PYTHON } else { 'python' }
$env:PYTHONUTF8 = '1'
$env:PYTHONUNBUFFERED = '1'
switch ($Action) {
    'resources' {
        if ($env:BUILD_NUMBER -notmatch '^\d+$') { throw 'BUILD_NUMBER must be set' }
        & $python tools/jenkins/emscripten_worker_resources.py --results project/emscripten/automation-results --build $env:BUILD_NUMBER
    }
    'prepare' {
        & $python tools/jenkins/run_emscripten_automation.py --reuse-prepared --prepare-only
    }
    'case' {
        if (!$env:BOXEDWINE_AUTOMATION_TARGET -or !$env:BOXEDWINE_AUTOMATION_APP -or !$env:BOXEDWINE_AUTOMATION_OUTPUT) {
            throw 'Automation target, app and output must be set'
        }
        & $python tools/jenkins/run_emscripten_automation.py --prepared --retries 3 --target $env:BOXEDWINE_AUTOMATION_TARGET --app $env:BOXEDWINE_AUTOMATION_APP --output $env:BOXEDWINE_AUTOMATION_OUTPUT
    }
}
exit $LASTEXITCODE
