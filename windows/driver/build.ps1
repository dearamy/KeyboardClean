param(
    [Parameter(Mandatory)]
    [string]$WdkRoot,
    [ValidateSet('x64', 'arm64')]
    [string]$Architecture = 'x64',
    [string]$CompilerBin
)

$ErrorActionPreference = 'Stop'
$kitVersion = '10.0.26100.0'
$frameworkVersion = '1.15'
$sdkRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$wdk = (Resolve-Path -LiteralPath $WdkRoot).Path
$incKernel = Join-Path $wdk "Include\$kitVersion\km"
$incShared = Join-Path $sdkRoot "Include\$kitVersion\shared"
$incCrt = Join-Path $sdkRoot "Include\$kitVersion\ucrt"
$incFramework = Join-Path $wdk "Include\wdf\kmdf\$frameworkVersion"
$libKernel = Join-Path $wdk "Lib\$kitVersion\km\$Architecture"
$libFramework = Join-Path $wdk "Lib\wdf\kmdf\$Architecture\$frameworkVersion"

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -property installationPath
if (-not $visualStudio) { throw 'Visual Studio C++ build tools are required.' }
$vcRoot = Join-Path $visualStudio 'VC\Tools\MSVC'
if ($CompilerBin) {
    $CompilerBin = (Resolve-Path -LiteralPath $CompilerBin).Path
    $version = Split-Path -Leaf (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $CompilerBin)))
    $incCompiler = Join-Path $vcRoot "$version\include"
} else {
    $tools = Get-ChildItem -LiteralPath $vcRoot -Directory |
        Sort-Object { [version]$_.Name } -Descending |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName "bin\Hostx64\$Architecture\cl.exe") } |
        Select-Object -First 1
    if (-not $tools) { throw "The MSVC $Architecture compiler is required." }
    $CompilerBin = Join-Path $tools.FullName "bin\Hostx64\$Architecture"
    $incCompiler = Join-Path $tools.FullName 'include'
}
$compiler = Join-Path $CompilerBin 'cl.exe'
$linker = Join-Path $CompilerBin 'link.exe'
foreach ($directory in @($incKernel, $incShared, $incCrt, $incFramework, $incCompiler, $libKernel, $libFramework)) {
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) { throw "Required kit directory is missing: $directory" }
}

$workspace = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = Join-Path $workspace ".build\driver-$Architecture"
New-Item -ItemType Directory -Path $output -Force | Out-Null
$object = Join-Path $output 'keyboard_filter.obj'
$driver = Join-Path $output 'KeyboardCleanFilter.sys'
$platform = if ($Architecture -eq 'x64') { @('/D_AMD64_', '/DAMD64') } else { @('/D_ARM64_', '/DARM64') }
$runtime = @()
if ($Architecture -eq 'arm64') {
    $libRuntime = Join-Path $sdkRoot "Lib\$kitVersion\um\arm64"
    $runtime = @("/libpath:$libRuntime", 'arm64rt.lib')
}

& $compiler /nologo /c /std:c17 /Zc:preprocessor- /kernel /W4 /WX /wd4324 /O2 /GS /guard:cf /Zl /D_WIN64 /DWINVER=0x0A00 `
    /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000000 /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=15 `
    @platform "/I$incKernel" "/I$incShared" "/I$incFramework" "/I$incCompiler" "/I$incCrt" `
    "/Fo$object" (Join-Path $PSScriptRoot 'keyboard_filter.c')
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $linker /nologo /driver /subsystem:native /entry:FxDriverEntry /nodefaultlib /dynamicbase /nxcompat `
    /integritycheck /guard:cf "/machine:$Architecture" "/out:$driver" $object `
    "/libpath:$libKernel" "/libpath:$libFramework" ntoskrnl.lib hal.lib WdfDriverEntry.lib WdfLdr.lib `
    BufferOverflowFastFailK.lib @runtime
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $driver
