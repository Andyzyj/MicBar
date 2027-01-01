param(
    [ValidateSet('x64', 'arm64')]
    [string]$Arch = 'x64'
)

$ErrorActionPreference = 'Stop'
if ($env:VSCMD_ARG_TGT_ARCH -and $env:VSCMD_ARG_TGT_ARCH -ne $Arch) {
    throw "The MSVC environment targets $env:VSCMD_ARG_TGT_ARCH. Set up the developer shell for $Arch first."
}

$compiler = (Get-Command cl.exe -CommandType Application | Select-Object -First 1).Source
$resourceCompiler = (Get-Command rc.exe -CommandType Application | Select-Object -First 1).Source
$compilerFlags = @('/nologo', '/std:c++17', '/permissive-', '/W4', '/WX', '/utf-8', '/O2', '/MT',
                   '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0A00', '/DWINVER=0x0A00')
$machine = "/MACHINE:$Arch"
$buildDirectory = Join-Path ([System.IO.Path]::GetTempPath()) ("MicBar-build-" + [Guid]::NewGuid().ToString('N'))
$resource = Join-Path $buildDirectory 'micbar.res'
$outputDirectory = Join-Path (Split-Path -Parent $PSScriptRoot) 'dist'
$outputName = "MicBar-Windows-$Arch.exe"
New-Item -ItemType Directory -Path $buildDirectory | Out-Null

try {
    Push-Location -LiteralPath $PSScriptRoot
    try {
        & $resourceCompiler /nologo /fo $resource micbar.rc
        if ($LASTEXITCODE) { throw 'Cannot compile MicBar resources' }
    } finally {
        Pop-Location
    }

    Push-Location -LiteralPath $buildDirectory
    try {
        if ($Arch -eq 'x64') {
            foreach ($test in 'tests', 'usage_tests') {
                & $compiler @compilerFlags /UNDEBUG "/Fe:$test.exe" (Join-Path $PSScriptRoot "$test.cpp") /link $machine
                if ($LASTEXITCODE) { throw "Cannot build MicBar $test" }
                & ".\$test.exe"
                if ($LASTEXITCODE) { throw "MicBar $test failed" }
            }
        }

        & $compiler @compilerFlags "/Fe:$outputName" (Join-Path $PSScriptRoot 'main.cpp') `
            (Join-Path $PSScriptRoot 'microphone.cpp') $resource ole32.lib uuid.lib shell32.lib user32.lib gdi32.lib `
            advapi32.lib wtsapi32.lib /link $machine /SUBSYSTEM:WINDOWS
        if ($LASTEXITCODE) { throw "Cannot build MicBar for $Arch" }

        New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
        $output = Join-Path $outputDirectory $outputName
        Move-Item -Force -LiteralPath $outputName -Destination $output
        Get-Item -LiteralPath $output
    } finally {
        Pop-Location
    }
} finally {
    Get-ChildItem -LiteralPath $buildDirectory -File | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
    Remove-Item -LiteralPath $buildDirectory
}
