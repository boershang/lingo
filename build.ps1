$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio or Visual Studio Build Tools with Desktop development with C++ is required.'
}
$originalEncoding = [Console]::OutputEncoding
try {
    [Console]::OutputEncoding = [Text.Encoding]::UTF8
    $install = & $vswhere -utf8 -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
} finally {
    [Console]::OutputEncoding = $originalEncoding
}
if (!$install) { throw 'The Visual Studio x64 C++ toolchain was not found.' }

$previousVsDev = $env:MOUSETRANSLATOR_VSDEV
$env:MOUSETRANSLATOR_VSDEV = Join-Path $install 'Common7\Tools\VsDevCmd.bat'
Push-Location $PSScriptRoot
try {
    New-Item -ItemType Directory -Force -Path build | Out-Null
    $command = 'call "%MOUSETRANSLATOR_VSDEV%" -no_logo -arch=x64 && rc /nologo /i src /fo build\lingo.res src\lingo.rc && cl /nologo /std:c++17 /utf-8 /O2 /MT /W4 /WX /EHsc /DUNICODE /D_UNICODE /DNOMINMAX /Fo:build\ src\main.cpp src\SelectionReader.cpp src\PdfSelection.cpp src\Translator.cpp src\OnlineTranslator.cpp /Fe:build\Lingo.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib uiautomationcore.lib winhttp.lib runtimeobject.lib advapi32.lib comctl32.lib build\lingo.res'
    & cmd.exe /d /c $command
    if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE." }
} finally {
    Pop-Location
    $env:MOUSETRANSLATOR_VSDEV = $previousVsDev
}
