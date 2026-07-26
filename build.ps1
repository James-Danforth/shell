param(
    [string]$Configuration = "Release",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

# Try to locate CMake
$CMakeCmd = "cmake"
if (-not (Get-Command "cmake" -ErrorAction SilentlyContinue)) {
    $CommonPaths = @(
        "C:\Program Files\CMake\bin\cmake.exe",
        "C:\Program Files (x86)\CMake\bin\cmake.exe"
    )
    foreach ($Path in $CommonPaths) {
        if (Test-Path $Path) {
            $CMakeCmd = $Path
            break
        }
    }
}

# If Clean switch is set, remove build directory
if ($Clean -and (Test-Path "build")) {
    Write-Host "Cleaning build directory..." -ForegroundColor Cyan
    Remove-Item -Path "build" -Recurse -Force
}

# Ensure build folder is configured
Write-Host "Configuring project with CMake ($Configuration)..." -ForegroundColor Cyan
& $CMakeCmd -B build -DCMAKE_BUILD_TYPE=$Configuration

# Compile the target
Write-Host "Building project ($Configuration)..." -ForegroundColor Cyan
& $CMakeCmd --build build --config $Configuration

# Display completion message and locate binary
$BinaryPath = ""
if ($IsWindows -or $env:OS -eq "Windows_NT") {
    $BinaryPath = "build\$Configuration\ish.exe"
} else {
    $BinaryPath = "build/ish"
}

if (Test-Path $BinaryPath) {
    Write-Host "`nBuild successful!" -ForegroundColor Green
    Write-Host "Executable generated at: $(Resolve-Path $BinaryPath)" -ForegroundColor Green
    
    # Copy the binary to the root directory
    $DestPath = Join-Path $PSScriptRoot "ish.exe"
    Copy-Item -Path $BinaryPath -Destination $DestPath -Force
    Write-Host "Copied executable to root: $(Resolve-Path $DestPath)" -ForegroundColor Cyan
} else {
    Write-Error "Build finished but executable was not found at: $BinaryPath"
}
