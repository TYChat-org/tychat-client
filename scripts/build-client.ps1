#requires -Version 7.0
<#
.SYNOPSIS
    编译 TYChat Qt 客户端（或协议层测试程序）。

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

.PARAMETER Test
    只编译协议层单元测试（tests/ + src/core/），产出 tychat-tests.exe。

.PARAMETER SharedDir
    共享契约头目录的 include 路径（相对仓库根目录，默认
    third_party/tychat-protocol/shared，即协议 submodule）。

.EXAMPLE
    pwsh -NoProfile -File scripts\build-client.ps1 -Clean
    pwsh -NoProfile -File scripts\build-client.ps1 -Test
#>
param(
    [string]$QtDir    = 'D:\Qt\6.8.3\mingw_64',
    [string]$MingwDir = 'D:\Qt\Tools\mingw1310_64',
    [string]$SharedDir = 'third_party/tychat-protocol/shared',
    [switch]$Clean,
    [switch]$Test,
    [switch]$Tool,
    [ValidateSet('probe', 'filetest')]
    [string]$ToolName = 'probe',
    [switch]$Backend
)

$ErrorActionPreference = 'Stop'
$ProgressPreference    = 'SilentlyContinue'

$isTest    = [bool]$Test
$isTool    = [bool]$Tool
$isBackend = [bool]$Backend

# ---------------------------------------------------------------------------
# 工具链
# ---------------------------------------------------------------------------
$Root      = Split-Path -Parent $PSScriptRoot
$ClientDir = $Root

# ---------------------------------------------------------------------------
# 并发构建保护
#
# 两个构建进程写同一个 obj 目录会互相覆盖 .o，表现为「随机某个 .o 缺失或截断」，
# 进而报 undefined reference——过去已经踩过三次。
#
# 用「文件句柄独占」而不是「文件存在即锁」：
#   - 持有者以 FileShare.Read 打开 build/.build.lock 并保持句柄；
#     进程正常结束或崩溃时 Windows 自动释放，不会留下僵尸锁
#   - 别人能读文件内容（拿到持有者 PID），但不能同时独占
#   - 用 `| head` 之类的管道会导致本脚本被 SIGPIPE 杀掉，旧实现会留下
#     永久持锁的僵尸文件；句柄方案天然免疫
#
# 退出码 3 表示「因并发而放弃」，与编译失败区分。
# ---------------------------------------------------------------------------
$LockDir  = Join-Path $Root 'build'
New-Item -ItemType Directory -Force -Path $LockDir | Out-Null
$LockFile = Join-Path $LockDir '.build.lock'

$lockHandle = $null
try {
    $lockHandle = [System.IO.File]::Open($LockFile,
                                         [System.IO.FileMode]::OpenOrCreate,
                                         [System.IO.FileAccess]::ReadWrite,
                                         [System.IO.FileShare]::Read)
    $lockHandle.SetLength(0)
    $bytes = [System.Text.Encoding]::ASCII.GetBytes([string]$PID)
    $lockHandle.Write($bytes, 0, $bytes.Length)
    $lockHandle.Flush()
} catch {
    $owner = 0
    try { $owner = [int]((Get-Content -LiteralPath $LockFile -Raw -ErrorAction Stop).Trim()) } catch { }

    Write-Output "BUILD_BUSY PID=$owner"
    Write-Host "另一个构建任务正在进行（PID $owner），本次已取消。" -ForegroundColor Yellow
    Write-Host "它结束后重试；若确认已卡死，结束该进程即可（锁随进程释放）" -ForegroundColor DarkGray
    exit 3
}

# ---------------------------------------------------------------------------
# 工具链 DLL 优先
#
# moc / windres 是 MinGW 编译的，运行时要去 PATH 里找 libstdc++-6.dll 等。
# 若机器上还装了别的 MinGW（如 RedPanda-Cpp 的 gcc 15），PATH 顺序一乱就会
# 加载到错误版本的运行时，表现为 exit 0xC0000135（DLL 找不到）或进程直接崩。
# 这里把本项目的 Qt 与 MinGW 放到最前，脚本不再依赖外部 PATH 的整洁度。
# ---------------------------------------------------------------------------
$env:PATH = (Join-Path $QtDir 'bin') + ';' + (Join-Path $MingwDir 'bin') + ';' + $env:PATH

$Gpp     = Join-Path $MingwDir 'bin\g++.exe'
$Windres = Join-Path $MingwDir 'bin\windres.exe'
$Moc     = Join-Path $QtDir    'bin\moc.exe'

foreach ($toolPath in @($Gpp, $Windres, $Moc)) {
    if (-not (Test-Path $toolPath)) { throw "缺少构建工具: $toolPath" }
}
if (-not (Test-Path $ClientDir)) { throw "找不到客户端目录: $ClientDir" }

# 关键：工作目录切到仓库根，之后一切路径相对这里且不含中文
Set-Location $ClientDir

$BuildRel = 'build/client'
$ObjRel   = if ($isBackend) { 'build/client/obj-backend' }
            elseif ($isTool) { 'build/client/obj-tool' }
            elseif ($isTest) { 'build/client/obj-test' }
            else { 'build/client/obj' }
$BinRel   = 'build/client/bin'

if ($Clean -and (Test-Path $BuildRel)) {
    Remove-Item -Recurse -Force $BuildRel
}
New-Item -ItemType Directory -Force -Path $ObjRel, $BinRel | Out-Null

function Get-RelPath([string]$AbsPath) {
    return ([System.IO.Path]::GetRelativePath($ClientDir, $AbsPath)).Replace('\', '/')
}

# ---------------------------------------------------------------------------
# 模式相关配置
# ---------------------------------------------------------------------------
if ($isBackend) {
    $scanDirs  = @('tools')
    $fileFilter = @('backend.cpp')
    $exeName   = 'TYChat-backend.exe'
    $libNames  = @('-lshell32', '-lole32', '-luuid', '-lcrypt32', '-lbcrypt')
    $extraFlag = @()
    $defines = @('-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DQT_NO_DEBUG')
    $title = '服务端启动器'
} elseif ($isTool) {
    # 工具也走 PluginManager（门面委托 xpr::Kernel），故须带上 src/xpr
    $scanDirs  = @('tools', 'src/core', 'src/xpr')
    $fileFilter = @("$ToolName.cpp")
    $exeName   = "tychat-$ToolName.exe"
    $libNames  = @('-lQt6Core', '-lQt6Network', '-lcrypt32', '-lbcrypt')
    $extraFlag = @()
    $defines = @(
        '-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DQT_NO_DEBUG',
        '-DQT_CORE_LIB', '-DQT_NETWORK_LIB'
    )
    $title = '探测工具'
} elseif ($isTest) {
    $scanDirs  = @('tests', 'src/core', 'src/ui', 'src/xpr')
    $exeName   = 'tychat-tests.exe'
    $libNames  = @('-lQt6Widgets', '-lQt6Gui', '-lQt6Core', '-lQt6Network', '-lcrypt32', '-lbcrypt')
    $extraFlag = @()
    $defines = @(
        '-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DQT_NO_DEBUG',
        '-DQT_CORE_LIB', '-DQT_GUI_LIB', '-DQT_WIDGETS_LIB', '-DQT_NETWORK_LIB'
    )
    $title = '单元与渲染测试'
} else {
    $scanDirs  = @('src')
    $exeName   = 'tychat.exe'
    $libNames  = @('-lQt6Widgets', '-lQt6Gui', '-lQt6Core', '-lQt6Network', '-lcrypt32', '-lbcrypt')
    $extraFlag = @('-mwindows')
    $defines = @(
        '-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DQT_NO_DEBUG',
        '-DQT_CORE_LIB', '-DQT_GUI_LIB', '-DQT_WIDGETS_LIB', '-DQT_NETWORK_LIB'
    )
    $title = '客户端'
}
$defines += '-DTYCHAT_VERSION="0.1.0"'

# ---------------------------------------------------------------------------
Write-Host "[1/5] 扫描源文件 ...（$title）" -ForegroundColor Cyan
$cppFiles = [System.Collections.Generic.List[System.IO.FileInfo]]::new()
$hFiles   = [System.Collections.Generic.List[System.IO.FileInfo]]::new()
foreach ($dir in $scanDirs) {
    if (-not (Test-Path $dir)) { throw "源目录不存在: $dir" }
    Get-ChildItem -Path $dir -Recurse -Filter '*.cpp' | ForEach-Object {
        # 文件名过滤只作用于 tools/（那里有 probe.cpp 和 backend.cpp 两个 main）
        if ($dir -eq 'tools' -and $fileFilter -and ($fileFilter -notcontains $_.Name)) { return }
        $cppFiles.Add($_)
    }
    Get-ChildItem -Path $dir -Recurse -Filter '*.h'   | ForEach-Object { $hFiles.Add($_) }
}
if ($cppFiles.Count -eq 0) { throw "没有找到 .cpp 源文件" }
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

# 资源文件（图标）：只有主程序需要，测试与 backend 都不加载 qrc
if (-not $isTest -and -not $isBackend) {
    $Rcc = Join-Path $QtDir 'bin\rcc.exe'
    $qrcSrc = 'resources/resources.qrc'
    if ((Test-Path $Rcc) -and (Test-Path $qrcSrc)) {
        $qrcOut = "$ObjRel/qrc_resources.cpp"
        & $Rcc $qrcSrc -o $qrcOut
        if ($LASTEXITCODE -ne 0) { throw 'rcc 编译资源失败' }
        $mocSources.Add($qrcOut)
        Write-Host '      rcc resources.qrc'
    }
}

# ---------------------------------------------------------------------------
Write-Host '[3/5] 编译资源 ...' -ForegroundColor Cyan
$resObj = "$ObjRel/app_res.o"
if ($isTest) {
    # 测试程序不需要 Windows 资源
    $resObj = $null
    Write-Host '      (测试模式跳过)'
} else {
    & $Windres -I 'resources' 'resources/app.rc' -o $resObj
    if ($LASTEXITCODE -ne 0) { throw 'windres 失败' }
}

# ---------------------------------------------------------------------------
Write-Host '[4/5] 编译 ...' -ForegroundColor Cyan
$qtInclude = (Join-Path $QtDir 'include').Replace('\', '/')
$includes = @(
    '-Isrc',
    "-I$SharedDir",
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
if ($resObj) { $objects.Add($resObj) }

# ---------------------------------------------------------------------------
Write-Host '[5/5] 链接 ...' -ForegroundColor Cyan
$exe    = "$BinRel/$exeName"
$libDir = (Join-Path $QtDir 'lib').Replace('\', '/')
$libs   = @('-L', $libDir) + $libNames + $extraFlag

# 用响应文件传对象列表：命令行参数过长或 PowerShell 数组展开异常时，
# ld 会静默丢掉一部分 .o，表现为莫名其妙的 undefined reference。
$rspRel = "$ObjRel/link.rsp"
$rspLines = foreach ($o in $objects) { '"' + $o.Replace('\', '/') + '"' }
Set-Content -Path $rspRel -Value $rspLines -Encoding ascii
& $Gpp "@$rspRel" '-o' $exe @libs
if ($LASTEXITCODE -ne 0) { throw '链接失败' }

$fullExe = Join-Path $ClientDir $exe
$size = (Get-Item $fullExe).Length / 1KB
Write-Host ''
Write-Host "构建成功: $fullExe ($([math]::Round($size, 1)) KB)" -ForegroundColor Green

# ---------------------------------------------------------------------------
# 主客户端：确保 build/client/bin 自带 Qt 运行库
#
# 不部署的话直接双击 exe 会弹「no Qt platform plugin could be initialized」，
# 因为 bin 目录里没有 platforms/qwindows.dll。部署走 ASCII 暂存目录，
# 规避 windeployqt 在中文路径下的老问题；已有 platforms 目录时跳过（省时间）。
# ---------------------------------------------------------------------------
if (-not $isTest -and -not $isTool -and -not $isBackend) {
    $binAbs = Join-Path $ClientDir $BinRel
    if (-not (Test-Path (Join-Path $binAbs 'platforms/qwindows.dll'))) {
        Write-Host '[+] 首次部署 Qt 运行库到 bin ...' -ForegroundColor Cyan
        $windeploy = Join-Path $QtDir 'bin\windeployqt.exe'
        if (-not (Test-Path $windeploy)) {
            Write-Warning "缺少 windeployqt，跳过部署：$windeploy"
        } else {
            $stage = Join-Path $env:TEMP 'tychat-deploy-dev'
            if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
            New-Item -ItemType Directory -Force -Path $stage | Out-Null
            Copy-Item $fullExe (Join-Path $stage 'tychat.exe')
            Push-Location $stage
            try {
                & $windeploy '--release' '--no-translations' '--no-system-d3d-compiler' `
                    '--no-opengl-sw' '--no-quick-import' '--verbose' '0' 'tychat.exe'
                if ($LASTEXITCODE -ne 0) { throw "windeployqt 失败（退出码 $LASTEXITCODE）" }
            } finally {
                Pop-Location
            }
            Get-ChildItem -Path $stage | ForEach-Object {
                Copy-Item $_.FullName (Join-Path $binAbs $_.Name) -Recurse -Force
            }
            Remove-Item -Recurse -Force $stage
            Write-Host '      完成，可以直接运行 build/client/bin/tychat.exe' -ForegroundColor DarkGray
        }
    }
}

# 离屏平台插件：测试模式也要用（windeployqt 不会部署它）。
# 一旦 bin/platforms 存在，Qt 就只在该目录找平台插件，缺 offscreen 会导致测试无法启动。
$platDir = Join-Path (Join-Path $ClientDir $BinRel) 'platforms'
$offscreen = Join-Path $QtDir 'plugins\platforms\qoffscreen.dll'
if ((Test-Path $platDir) -and -not (Test-Path (Join-Path $platDir 'qoffscreen.dll')) -and
    (Test-Path $offscreen)) {
    Copy-Item $offscreen $platDir
}
