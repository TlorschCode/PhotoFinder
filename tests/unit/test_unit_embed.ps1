param (
    # Required CMake target name (e.g., "unit_embedding_test")
    [Parameter(Mandatory=$true, Position=0)]
    [string]$Target,

    # Optional test image path with your default value
    [Parameter(Position=1)]
    [string]$TestImage = 'C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\assets\Piano.jpg'
)

# 1. Build the target
Set-Location ../../../

cmake --build --preset windows-msvc-debug --target $Target -- /verbosity:quiet
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

# 2. Set the environment variable
$env:PHOTOFINDER_EMBEDDING_TEST_IMAGE = $TestImage

# 3. Convert target name to CTest regex format (replaces first '_' with '/')
$ctestRegex = $Target -replace '^([^_]+)_', '$1/'

# 4. Run the test
ctest --test-dir '.\out\build\windows-msvc-x64' -C Debug -R $ctestRegex --output-on-failure
