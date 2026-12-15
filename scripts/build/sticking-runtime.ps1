function Initialize-StickingDevelopmentRuntime([string]$Workspace) {
    $runtimeBase = Join-Path $Workspace 'runtime'
    $runtimeRoot = Join-Path $runtimeBase 'sticking_dev_20261108'
    $runtimeMarker = Join-Path $runtimeRoot '.sticking-runtime'
    if (-not (Test-Path -LiteralPath $runtimeBase -PathType Container) -or
        ((Get-Item -LiteralPath $runtimeBase -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
        throw "Sticking runtime parent is missing or redirected: $runtimeBase"
    }
    if (-not (Test-Path -LiteralPath $runtimeRoot)) {
        New-Item -ItemType Directory -Path $runtimeRoot | Out-Null
        [System.IO.File]::WriteAllText($runtimeMarker, "MiaCodeSticking.runtime.v1`n")
    }
    if (-not (Test-Path -LiteralPath $runtimeRoot -PathType Container) -or
        ((Get-Item -LiteralPath $runtimeRoot -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
        throw "Sticking runtime directory is redirected: $runtimeRoot"
    }
    if (-not (Test-Path -LiteralPath $runtimeMarker -PathType Leaf) -or
        ((Get-Item -LiteralPath $runtimeMarker -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint) -or
        (Get-Content -LiteralPath $runtimeMarker -Raw).Trim() -ne 'MiaCodeSticking.runtime.v1') {
        throw "Sticking runtime marker is missing or invalid: $runtimeMarker"
    }
    $runtimeTemp = Join-Path $runtimeRoot 'temp'
    if ((Test-Path -LiteralPath $runtimeTemp) -and
        (-not (Test-Path -LiteralPath $runtimeTemp -PathType Container) -or
        ((Get-Item -LiteralPath $runtimeTemp -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint))) {
        throw "Sticking temporary directory is redirected or invalid: $runtimeTemp"
    }
    return $runtimeRoot
}
