param(
    [string]$Executable,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ApplicationArguments
)

$workspace = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$parent = Split-Path -Parent $workspace
if ((Split-Path -Leaf $parent) -eq 'worktrees' -and (Test-Path -LiteralPath (Join-Path $parent '..\baseline.json'))) {
    $workspace = [System.IO.Path]::GetFullPath((Split-Path -Parent $parent))
}
if (!(Test-Path -LiteralPath (Join-Path $workspace 'runtime'))) {
    New-Item -ItemType Directory -Path (Join-Path $workspace 'runtime') | Out-Null
}
. (Join-Path $PSScriptRoot 'build\sticking-runtime.ps1')
$buildRoot = [System.IO.Path]::GetFullPath((Join-Path $workspace 'build'))
$distRoot = [System.IO.Path]::GetFullPath((Join-Path $workspace 'dist'))

if (-not $Executable) {
    $candidates = @(
        (Join-Path $buildRoot 'better_unified\MiaCode.exe'),
        (Join-Path $buildRoot 'MiaCode.exe'),
        (Join-Path $buildRoot 'Release\MiaCode.exe'),
        (Join-Path $buildRoot 'sticking_dev_20261108\Release\MiaCode.exe'),
        (Join-Path $buildRoot 'sticking_dev_20261108\bin\Release\MiaCode.exe'),
        (Join-Path $buildRoot 'sticking_dev_20261108\bin\MiaCode.exe')
    )
    $Executable = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $Executable) {
    throw 'No hand-order executable exists in this workspace build or dist directory.'
}

$resolvedExecutable = (Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path
$inBuild = $resolvedExecutable.StartsWith($buildRoot + [System.IO.Path]::DirectorySeparatorChar,
    [System.StringComparison]::OrdinalIgnoreCase)
$inDist = $resolvedExecutable.StartsWith($distRoot + [System.IO.Path]::DirectorySeparatorChar,
    [System.StringComparison]::OrdinalIgnoreCase)
if (-not ($inBuild -or $inDist)) {
    throw 'The executable must be inside this workspace build or dist directory.'
}

$previousRuntimeRoot = $env:MIACODE_HAND_ORDER_RUNTIME_ROOT
$previousLogDir = $env:MIACODE_LOG_DIR
$previousTemp = $env:TEMP
$previousTmp = $env:TMP
$previousTmpDir = $env:TMPDIR
try {
    $runtimeRoot = Initialize-StickingDevelopmentRuntime $workspace
    $runtimeTemp = Join-Path $runtimeRoot 'temp'
    New-Item -ItemType Directory -Path $runtimeTemp -Force | Out-Null
    $env:MIACODE_HAND_ORDER_RUNTIME_ROOT = $runtimeRoot
    $env:MIACODE_LOG_DIR = Join-Path $runtimeRoot 'logs'
    $env:TEMP = $runtimeTemp
    $env:TMP = $runtimeTemp
    $env:TMPDIR = $runtimeTemp
    & $resolvedExecutable @ApplicationArguments
}
finally {
    $env:MIACODE_HAND_ORDER_RUNTIME_ROOT = $previousRuntimeRoot
    $env:MIACODE_LOG_DIR = $previousLogDir
    $env:TEMP = $previousTemp
    $env:TMP = $previousTmp
    $env:TMPDIR = $previousTmpDir
}
