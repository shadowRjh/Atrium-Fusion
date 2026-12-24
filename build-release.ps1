#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateRange(1,64)][int]$Jobs = 5,
    [string]$NuGetSource
)
$ErrorActionPreference = 'Stop'

function Invoke-BuildStep {
    param([string]$Tool, [string[]]$Arguments)
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed with exit code $LASTEXITCODE" }
}

# Use a new build and packaging directory. Never import an installed profile.
Push-Location -LiteralPath $PSScriptRoot
$originalEnv = @{}
Get-ChildItem Env: | ForEach-Object { $originalEnv[$_.Name] = $_.Value }
try {
    if (-not $IsWindows) { throw 'Windows x64 is required.' }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue) -or $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (-not $vs) { throw 'Install the Visual Studio C++ x64 build tools.' }
        $vars = & cmd.exe /d /c ('call "{0}\VC\Auxiliary\Build\vcvars64.bat" >nul && set' -f $vs)
        if ($LASTEXITCODE -ne 0) { throw 'Could not load the x64 Visual Studio environment.' }
        foreach ($line in $vars) {
            if ($line -match '^([^=]+)=(.*)$') {
                [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2],'Process')
            }
        }
        $cmakeRoot = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake"
        $env:Path = "$cmakeRoot\CMake\bin;$cmakeRoot\Ninja;$env:Path"
    }
    foreach ($tool in 'cl.exe','cmake','ctest','ninja','cargo','dotnet','python') {
        Get-Command $tool -ErrorAction Stop | Out-Null
    }

    $name = 'Atrium-Fusion-3.1.0-win-x64'
    $work = Join-Path $PSScriptRoot ('.work\r-' + [guid]::NewGuid().ToString('N').Substring(0,8))
    $stage = Join-Path $work $name
    $build = Join-Path $work 'build'
    New-Item -ItemType Directory -Path "$stage\TestProfile" -Force | Out-Null
    $env:VSLANG = '1033'
    $env:CARGO_TARGET_DIR = Join-Path $work 'rust'
    $env:CARGO_ENCODED_RUSTFLAGS = @('-C','target-feature=+crt-static',"--remap-path-prefix=$PSScriptRoot=.") -join [char]31
    $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
    $env:DOTNET_NOLOGO = '1'

    Invoke-BuildStep cargo @('fetch','--locked')
    Invoke-BuildStep cargo @('test','--offline','--locked')
    Invoke-BuildStep cargo @('build','--offline','--locked','--lib','--release')
    Invoke-BuildStep cmake @('-S','native','-B',$build,'-G','Ninja','-DCMAKE_BUILD_TYPE=Release',
        '-DATRIUM_SHARED_AUDIO_GPU=ON','-DATRIUM_DEVELOPMENT=ON','-DATRIUM_BUILD_TESTS=ON',
        "-DFUSION_LIB:FILEPATH=$env:CARGO_TARGET_DIR\release\atrium_fusion.lib")
    $tests = @('peripheral','display_settings','bar_edge','capture_policy','near_hover',
        'hover_wave','tray_match','quick_toggles','quiet_profile','stage_scroll','win_key',
        'win32_path','parsers','launchpad_model','folder_stacks','folder_stack_layout',
        'glass_present_retry','audio_popup_gpu','icon_cache','panel_fixes','desktop_backdrop_target',
        'launchpad_categories')
    $targets = $tests | ForEach-Object { $_ + '_tests' }
    Invoke-BuildStep cmake (@('--build',$build,'--parallel',"$Jobs",'--target','atrium_core') + $targets)
    $filter = '^(' + (($tests + 'game_pause') -join '|') + ')$'
    Invoke-BuildStep ctest @('--test-dir',$build,'-R',$filter,'--no-tests=error','--timeout','30','--output-on-failure')

    $project = 'settings\Atrium.Settings\Atrium.Settings.csproj'
    $restore = @('restore',$project,'--locked-mode')
    if ($NuGetSource) { $restore += @('--source',$NuGetSource,'-p:NuGetAudit=false') }
    Invoke-BuildStep dotnet @('run','--project','tests/PeripheralIdentity','-c','Release','-p:NuGetAudit=false')
    Invoke-BuildStep dotnet $restore
    Invoke-BuildStep dotnet @('publish',$project,'-c','Release','--no-restore','-o',"$stage\Settings",
        '-p:AtriumDevelopment=true','-p:AtriumPortableStartup=true','-p:DebugType=None','-p:DebugSymbols=false','-p:CopyOutputSymbolsToPublishDirectory=false')

    Invoke-BuildStep python @('tools/pack-readers.py',$stage)
    Copy-Item -LiteralPath "$build\Atrium.exe",'LICENSE','README.md' -Destination $stage
    Copy-Item -LiteralPath 'locales' -Destination $stage -Recurse
    Copy-Item -LiteralPath 'assets\fonts' -Destination "$stage\Fonts" -Recurse
    Copy-Item -LiteralPath 'assets\apps\README.md' -Destination "$stage\Settings\Assets\Apps"
    [ordered]@{
        version = 2
        startOnLogin = $false
        autoUpdate = $false
        hideTaskbar = $false
        trayHost = $false
        winKeyStart = $false
        hideBanners = $false
        showPeripherals = $true
        peripheralOptions = '{}'
    } | ConvertTo-Json | Set-Content -LiteralPath "$stage\TestProfile\settings.json" -Encoding utf8NoBOM

    foreach ($rel in 'Atrium.exe','Settings\Atrium.Settings.exe','Settings\Atrium.Settings.pri','Settings\Atrium.Settings.dll','Fonts\MiSans-Medium.otf','locales\zh-Hans.json') {
        if (-not (Test-Path -LiteralPath (Join-Path $stage $rel) -PathType Leaf)) { throw "Missing $rel" }
    }
    if (Get-ChildItem $stage -Recurse -File -Include *.pdb,*.log,*.dmp) { throw 'Unexpected debug files in release.' }
    New-Item -ItemType Directory -Path 'dist' -Force | Out-Null
    $zip = Join-Path $work "$name.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip,[IO.Compression.CompressionLevel]::Optimal,$true)
    Copy-Item -LiteralPath $zip -Destination 'dist' -Force
    Get-FileHash -LiteralPath "dist\$name.zip" -Algorithm SHA256
}
finally {
    Pop-Location
    # Restore the calling shell's toolchain, including after an interrupted build.
    foreach ($key in @((Get-ChildItem Env:).Name)) {
        if (-not $originalEnv.ContainsKey($key)) { [Environment]::SetEnvironmentVariable($key,$null,'Process') }
    }
    foreach ($key in $originalEnv.Keys) {
        [Environment]::SetEnvironmentVariable($key,$originalEnv[$key],'Process')
    }
}
