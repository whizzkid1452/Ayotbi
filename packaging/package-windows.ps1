param(
    [Parameter(Mandatory = $true)][string]$BuildDirectory,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [string]$IsccPath = "ISCC.exe",
    [string]$SignToolPath = "signtool.exe",
    [switch]$Sign
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Invoke-Checked {
    param([string]$Executable, [string[]]$Arguments)
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) { throw "도구 실행에 실패했습니다. $Executable ($LASTEXITCODE)" }
}

$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$cache = Get-Content -LiteralPath (Join-Path $build "CMakeCache.txt")
if (-not ($cache -match '^CMAKE_BUILD_TYPE:[^=]+=Release$') -or -not ($cache -match '^BUILD_TESTING:[^=]+=OFF$')) {
    throw "Windows 설치 후보에는 테스트가 꺼진 Release 빌드가 필요합니다."
}

if (Test-Path -LiteralPath $OutputDirectory) { throw "새 출력 폴더가 필요합니다." }
$output = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$stage = Join-Path $output "install"
Invoke-Checked "cmake" @("--install", $build, "--prefix", $stage, "--component", "Desktop")

$exe = Join-Path $stage "Ayotbi.exe"
$required = @("Ayotbi.exe", "Ayotbi Audio Probe.exe", "Ayotbi Plugin Probe.exe", "Ayotbi Render Worker.exe",
    "ayotbi-project.exe", "ayotbi-version.exe", "ayotbi-build-info.exe")
foreach ($file in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $file) -PathType Leaf)) { throw "필수 파일이 없습니다. $file" }
}

$binary = [System.IO.File]::OpenRead($exe)
$reader = [System.IO.BinaryReader]::new($binary)
try {
    if ($reader.ReadUInt16() -ne 0x5A4D) { throw "PE 실행 파일이 필요합니다." }
    $binary.Position = 0x3C
    $binary.Position = $reader.ReadUInt32()
    if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) { throw "Windows x64 빌드가 필요합니다." }
} finally {
    $reader.Dispose()
}

$sine = Join-Path $stage "Plugins\Ayotbi Sine.vst3"
if (-not (Test-Path -LiteralPath $sine -PathType Container)) { throw "번들 Sine 플러그인이 없습니다." }
$buildInfo = Invoke-Checked (Join-Path $stage "ayotbi-build-info.exe") @() | Out-String
$tools = Invoke-Checked (Join-Path $stage "ayotbi-version.exe") @("tools") | Out-String
$buildInfo | Set-Content -LiteralPath (Join-Path $output "build-info.json") -Encoding UTF8
$tools | Set-Content -LiteralPath (Join-Path $output "git-tools.json") -Encoding UTF8

$scanPath = Join-Path $output "sine-scan.json"
$scanErrors = [System.IO.Path]::GetTempFileName()
try {
    # The probe uses the Windows GUI subsystem, so collect its streams and exit code explicitly.
    $probe = Join-Path $stage "Ayotbi Plugin Probe.exe"
    $probeArguments = @("--scan", "--format", "VST3", "--candidate", ('"{0}"' -f $sine))
    $process = Start-Process -FilePath $probe -ArgumentList $probeArguments -NoNewWindow -PassThru -Wait `
        -RedirectStandardOutput $scanPath -RedirectStandardError $scanErrors
    $scan = Get-Content -LiteralPath $scanPath -Raw
    if ($process.ExitCode -ne 0 -or [string]::IsNullOrWhiteSpace($scan)) {
        $errorOutput = Get-Content -LiteralPath $scanErrors -Raw
        throw "Sine 검색 보고서를 받지 못했습니다. (종료 코드 $($process.ExitCode)) $scan $errorOutput"
    }
} finally {
    Remove-Item -LiteralPath $scanErrors
}

$scanReport = $scan | ConvertFrom-Json
if (-not $scanReport -or -not $scanReport.PSObject.Properties["results"] -or -not $scanReport.PSObject.Properties["failedCandidates"]) {
    throw "Sine 검색 보고서 형식이 올바르지 않습니다. $scan"
}
$sineFound = $scanReport.results |
    Where-Object { $_.status -eq "passed" } |
    ForEach-Object { $_.plugins } |
    Where-Object { $_.name -eq "Ayotbi Sine" -and $_.status -eq "passed" }
if (-not ($tools | ConvertFrom-Json).found -or $scanReport.failedCandidates -or -not $sineFound) {
    throw "설치 후보에서 Git/LFS 또는 Sine 검색에 실패했습니다."
}

$version = ($buildInfo | ConvertFrom-Json).version
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "앱 버전이 유효하지 않습니다." }

function Sign-ReleaseFile {
    param([string]$File)
    Invoke-Checked $SignToolPath @("sign", "/fd", "SHA256", "/td", "SHA256", "/tr", $env:AYOTBI_WIN_TIMESTAMP_URL,
        "/sha1", $env:AYOTBI_WIN_CERT_THUMBPRINT, $File)
    Invoke-Checked $SignToolPath @("verify", "/pa", "/all", $File)
}

if ($Sign) {
    if ($env:AYOTBI_WIN_CERT_THUMBPRINT -notmatch '^[0-9A-Fa-f]{40}$' -or $env:AYOTBI_WIN_TIMESTAMP_URL -notmatch '^https://') {
        throw "서명 인증서 지문과 HTTPS 타임스탬프 주소가 필요합니다."
    }

    Get-ChildItem -LiteralPath $stage -Recurse -File |
        Where-Object { $_.Extension -in @(".exe", ".dll", ".vst3") } |
        ForEach-Object { Sign-ReleaseFile $_.FullName }
}

$definition = Join-Path $PSScriptRoot "windows\Ayotbi.iss"
Invoke-Checked $IsccPath @("/DStageFolder=$stage", "/DOutputFolder=$output", "/DAyotbiVersion=$version", $definition)
$installer = Join-Path $output "Ayotbi-$version-windows-x64.exe"
if ($Sign) { Sign-ReleaseFile $installer }
$checksum = Get-FileHash -LiteralPath $installer -Algorithm SHA256
"$($checksum.Hash.ToLowerInvariant())  $([System.IO.Path]::GetFileName($installer))" |
    Set-Content -LiteralPath (Join-Path $output "SHA256SUMS.txt") -Encoding ASCII
Write-Output "패키지 확인 완료. $installer"
