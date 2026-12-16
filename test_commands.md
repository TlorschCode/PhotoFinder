## textimagetest
cmake --build --preset windows-msvc-debug --target unit_ -- /verbosity:quiet
ctest --test-dir '.\out\build\windows-msvc-x64' -C Debug -R 'unit/' --output-on-failure
ctest --test-dir '.\out\build\windows-msvc-x64' -C Debug -R 'unit/database_create_test' --output-on-failure

## image_embedding_test
$env:PHOTOFINDER_EMBEDDING_TEST_IMAGE = 'C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\assets\dog.png'
cmake --build --preset windows-msvc-debug --target unit_image_embedding_test -- /verbosity:quiet
ctest --test-dir '.\out\build\windows-msvc-x64' -C Debug -R 'integration/textimagetest' --output-on-failure

## Run All
cmake --build build && ctest --test-dir build --output-on-failure
