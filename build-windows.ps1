param(
    [string] $Sdk = 'C:\workspace\PS3DK-Fenix\ps3-sdk-v0.37.8-windows-x86_64',
    [string] $Ya2d = 'C:\workspace\PS3DK-Fenix\ya2d_ps3\libya2d',
    [string] $Output = (Join-Path $PSScriptRoot 'dist')
)

$ErrorActionPreference = 'Stop'
$Sdk = (Resolve-Path -LiteralPath $Sdk).Path
$Ya2d = (Resolve-Path -LiteralPath $Ya2d).Path
$env:PS3DK = $Sdk
$env:PATH = "$Sdk\bin;$Sdk\ppu\bin;$env:PATH"

function Invoke-Tool([string] $Program, [string[]] $Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE." }
}

$Output = (New-Item -ItemType Directory -Force $Output).FullName
$build = (New-Item -ItemType Directory -Force "$Output\build").FullName
$payload = (New-Item -ItemType Directory -Force "$build\package").FullName
$headers = (New-Item -ItemType Directory -Force "$build\headers\ya2d").FullName
$compiler = "$Sdk\ppu\bin\ppu-gcc.exe"
$portlibs = "$Sdk\portlibs\ppu"
$flags = @('-std=gnu99', '-O2', '-fcommon', "-I$Sdk/ppu/include", "-I$portlibs/include")
Copy-Item "$Ya2d\include\*.h" $headers -Force
Copy-Item "$PSScriptRoot\pkgfiles\*" $payload -Recurse -Force

$objects = foreach ($file in Get-ChildItem "$Ya2d\source" -Filter '*.c' | Where-Object Name -ne 'ya2d.c') {
    $object = "$build\$($file.BaseName).o"
    Invoke-Tool $compiler ($flags + @('-DBIGENDIAN', "-I$Ya2d/include", '-c', $file.FullName, '-o', $object))
    $object
}
$objects += foreach ($file in Get-ChildItem "$PSScriptRoot\source" -Filter '*.c') {
    $object = "$build\$($file.BaseName).o"
    Invoke-Tool $compiler ($flags + @("-I$PSScriptRoot/include", "-I$build/headers",
        "-I$portlibs/include/freetype2", '-c', $file.FullName, '-o', $object))
    $object
}

$elf = "$build\Fenix-Send-to-PS3.elf"
$libs = @('-lfont3d', '-ltiny3d', '-lfreetype', '-lz', '-lsimdmath', '-lgcm_sys', '-lrsx',
    '-lio', '-lsysutil', '-lrt', '-llv2', '-lpngdec', '-ljpgdec', '-lsysmodule', '-lsysfs',
    '-lnetctl', '-lnet', '-lstdc++', '-lm')
Invoke-Tool $compiler (@('-o', $elf) + @($objects | Sort-Object) + @("$PSScriptRoot/lib/libfenix_tls.a", "-L$Sdk/ppu/lib", "-L$portlibs/lib",
    '-Wl,--start-group') + $libs + @('-Wl,--end-group'))
Invoke-Tool "$Sdk\bin\sprxlinker.exe" @($elf)

$contentId = 'UP0001-PSDROP001_00-0000000000000000'
$sfo = "$payload\PARAM.SFO"
$eboot = "$payload\USRDIR\EBOOT.BIN"
$debug = "$Output\Fenix-Send-to-PS-PS3.pkg"
$hen = "$Output\Fenix-Send-to-PS-PS3-HEN.pkg"
Invoke-Tool "$Sdk\bin\sfo.exe" @('--fromxml', "$PSScriptRoot\sfo.xml", $sfo)
Invoke-Tool "$Sdk\bin\sfo.exe" @('validate', $sfo)
Invoke-Tool "$Sdk\bin\fself.exe" @('-n', $elf, $eboot, $contentId)
Invoke-Tool "$Sdk\bin\pkg.exe" @("--contentid=$contentId", $payload, $debug)
Invoke-Tool "$Sdk\bin\make_self_npdrm.exe" @($elf, $eboot, $contentId)
Invoke-Tool "$Sdk\bin\pkg.exe" @("--contentid=$contentId", $payload, $hen)
Invoke-Tool "$Sdk\bin\pkg.exe" @('--list', $hen)
Invoke-Tool "$Sdk\bin\package_finalize.exe" @($hen)
if ([Convert]::ToHexString(([IO.File]::ReadAllBytes($hen))[0..7]) -ne '7F504B4780000001') {
    throw 'Invalid HEN package header.'
}
