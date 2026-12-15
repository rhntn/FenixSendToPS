param(
    [Parameter(Mandatory)] [string] $Sdk,
    [Parameter(Mandatory)] [string] $BearSslSource,
    [Parameter(Mandatory)] [string] $Output
)

$ErrorActionPreference = 'Stop'
$sdkPath = (Resolve-Path -LiteralPath $Sdk).Path
$sourcePath = (Resolve-Path -LiteralPath $BearSslSource).Path
$destination = [IO.Path]::GetFullPath($Output)
New-Item -ItemType Directory -Force -Path $destination | Out-Null
$compiler = Join-Path $sdkPath 'ppu/bin/powerpc64-ps3-elf-gcc.exe'
$archiveTool = Join-Path $sdkPath 'ppu/bin/powerpc64-ps3-elf-ar.exe'
$sources = @(Get-Item -LiteralPath (Join-Path $PSScriptRoot 'tls/fx_tls.c')) +
    @(Get-ChildItem -LiteralPath (Join-Path $sourcePath 'src') -Recurse -Filter '*.c' -File | Sort-Object FullName)
$flags = @(
    '-std=c99', '-Os', '-ffunction-sections', '-fdata-sections', '-DBR_POWER8=0',
    '-DBR_USE_URANDOM=0', '-DBR_USE_WIN32_RAND=0', '-DBR_USE_UNIX_TIME=0', '-DBR_USE_WIN32_TIME=0',
    '-I', (Join-Path $sourcePath 'inc'), '-I', (Join-Path $sourcePath 'src'),
    '-I', (Join-Path $PSScriptRoot 'include')
)
$list = foreach ($source in $sources) {
    $object = Join-Path $destination ($source.BaseName + '.o')
    & $compiler @flags -c $source.FullName -o $object
    if ($LASTEXITCODE) { throw "Could not compile $($source.Name) ($LASTEXITCODE)" }
    '"' + $object.Replace('\', '/') + '"'
}
$responseFile = Join-Path $destination 'objects.rsp'
[IO.File]::WriteAllLines($responseFile, [string[]]$list)
$archive = Join-Path $destination 'libfenix_tls.a'
& $archiveTool rcsD $archive "@$responseFile"
if ($LASTEXITCODE) { throw "Could not create the TLS archive ($LASTEXITCODE)" }
$archive
