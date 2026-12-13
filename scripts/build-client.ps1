#requires -Version 7.0
<#
.SYNOPSIS
    编译 TYChat Qt 客户端。

.DESCRIPTION
    为什么不用 CMake / mingw32-make：
      项目位于含中文的绝对路径下。mingw32-make 调用 cmake.exe 时，
      命令行参数按 ANSI 代码页被 CRT 转码，中文路径无法还原，
      表现为 VerifyGlobs / AutogenInfo "not readable"；
      moc.exe 同理（Qt6 用 QString::fromUtf8 解析 argv，GBK 字节被当 UTF-8）。

    解法：把工作目录切到 client/，只向 moc / g++ / windres 传不含中文的
    相对路径，且统一使用正斜杠（反斜杠会让 MinGW 的 ld 解析出错）。

.PARAMETER QtDir
    Qt 套件目录，必须是 MinGW 构建版本。

.PARAMETER MingwDir
    与 Qt 套件匹配的 MinGW 工具链目录。

.PARAMETER Clean
    先清空构建目录。

.EXAMPLE
    pwsh -NoProfile -File scripts\build-client.ps1 -Clean
#>
param(
    [string]$QtDir    = 'D:\Qt\6.8.3\mingw_64',
    [string]$MingwDir = 'D:\Qt\Tools\mingw1310_64',
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$ProgressPreference    = 'SilentlyContinue'

# ---------------------------------------------------------------------------
# 工具链
# ---------------------------------------------------------------------------
$Root      = Split-Path -Parent $PSScriptRoot
$ClientDir = Join-Path $Root 'client'

$Gpp     = Join-Path $MingwDir 'bin\g++.exe'
$Windres = Join-Path $MingwDir 'bin\windres.exe'
$Moc     = Join-Path $QtDir    'bin\moc.exe'

foreach ($tool in @($Gpp, $Windres, $Moc)) {
    if (-not (Test-Path $tool)) { throw "缺少构建工具: $tool" }
}
if (-not (Test-Path $ClientDir)) { throw "找不到客户端目录: $ClientDir" }

# 关键：工作目录切到 client/，之后一切路径相对这里且不含中文
Set-Location $ClientDir

$BuildRel = '../build/client'
$ObjRel   = '../build/client/obj'
$BinRel   = '../build/client/bin'

if ($Clean -and (Test-Path $BuildRel)) {
    Remove-Item -Recurse -Force $BuildRel
}
New-Item -ItemType Directory -Force -Path $ObjRel, $BinRel | Out-Null

function Get-RelPath([string]$AbsPath) {
    return ([System.IO.Path]::GetRelativePath($ClientDir, $AbsPath)).Replace('\', '/')
}

# ---------------------------------------------------------------------------
Write-Host '[1/5] 扫描源文件 ...' -ForegroundColor Cyan
$cppFiles = @(Get-ChildItem -Path 'src' -Recurse -Filter '*.cpp' | Sort-Object FullName)
$hFiles   = @(Get-ChildItem -Path 'src' -Recurse -Filter '*.h'   | Sort-Object FullName)
if ($cppFiles.Count -eq 0) { throw '在 client\src 下没有找到 .cpp 源文件' }
Write-Host "      C++ 源文件: $($cppFiles.Count) 个，头文件: $($hFiles.Count) 个"

# ---------------------------------------------------------------------------
Write-Host '[2/5] 运行 moc ...' -ForegroundColor Cyan
$mocSources = [System.Collections.Generic.List[string]]::new()
foreach ($h in $hFiles) {
    if (Select-String -Path $h.FullName -Pattern 'Q_OBJECT|Q_GADGET' -Quiet) {
        $relSrc = Get-RelPath $h.FullName
        $relOut = "$ObjRel/moc_$($h.BaseName).cpp"
        & $Moc $relSrc -o $relOut
        if ($LASTEXITCODE -ne 0) { throw "moc 失败: $relSrc" }
        $mocSources.Add($relOut)
        Write-Host "      moc $($h.Name)"
    }
}
if ($mocSources.Count -eq 0) { Write-Host '      (无需 moc 的头文件)' }

# ---------------------------------------------------------------------------
Write-Host '[3/5] 编译资源 ...' -ForegroundColor Cyan
$resObj = "$ObjRel/app_res.o"
& $Windres -I 'resources' 'resources/app.rc' -o $resObj
if ($LASTEXITCODE -ne 0) { throw 'windres 失败' }

# ---------------------------------------------------------------------------
Write-Host '[4/5] 编译 ...' -ForegroundColor Cyan
$qtInclude = (Join-Path $QtDir 'include').Replace('\', '/')
$defines = @(
    '-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DQT_NO_DEBUG',
    '-DQT_CORE_LIB', '-DQT_GUI_LIB', '-DQT_WIDGETS_LIB', '-DQT_NETWORK_LIB',
    '-DTYCHAT_VERSION="0.1.0"'
)
$includes = @(
    '-Isrc',
    "-I$ObjRel",
    "-I$qtInclude",
    "-I$qtInclude/QtCore",
    "-I$qtInclude/QtGui",
    "-I$qtInclude/QtWidgets",
    "-I$qtInclude/QtNetwork"
)
$flags = @('-std=c++17', '-O2', '-Wall', '-Wextra', '-pipe') + $defines + $includes

$objects = [System.Collections.Generic.List[string]]::new()
$allCpp  = @($cppFiles | ForEach-Object { Get-RelPath $_.FullName }) + $mocSources

foreach ($src in $allCpp) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $obj  = "$ObjRel/$name.o"
    Write-Host "      g++ $src"
    & $Gpp @flags '-c' $src '-o' $obj
    if ($LASTEXITCODE -ne 0) { throw "编译失败: $src" }
    $objects.Add($obj)
}
$objects.Add($resObj)

# ---------------------------------------------------------------------------
Write-Host '[5/5] 链接 ...' -ForegroundColor Cyan
$exe   = "$BinRel/tychat.exe"
$libDir = (Join-Path $QtDir 'lib').Replace('\', '/')
$libs = @(
    '-L', $libDir,
    '-lQt6Widgets', '-lQt6Gui', '-lQt6Core', '-lQt6Network',
    '-static-libgcc', '-static-libstdc++', '-mwindows'
)
& $Gpp $objects.ToArray() '-o' $exe @libs
if ($LASTEXITCODE -ne 0) { throw '链接失败' }

$fullExe = Join-Path $ClientDir $exe
$size = (Get-Item $fullExe).Length / 1KB
Write-Host ''
Write-Host "构建成功: $fullExe ($([math]::Round($size, 1)) KB)" -ForegroundColor Green
