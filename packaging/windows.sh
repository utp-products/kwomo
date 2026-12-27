#!/bin/sh
# Builds the Windows zip on Linux: sh packaging/windows.sh
# On Debian or Ubuntu it needs cmake, make, curl, zip and g++-mingw-w64-x86-64-posix.
# The tests are left in build-windows/tests, to be run on Windows: .github/workflows/release.yml does.
set -e
cd "$(dirname "$0")/.."

sdl=3.4.16
sum=c7ef65bd72eabac6e5b535411dbd8d5824d0aab24fd62ff8812666b336f18a9c
b=build-windows
mkdir -p $b
tar=$b/SDL3-devel-$sdl-mingw.tar.gz
[ -f $tar ] || { curl -fsSL -o $tar.part https://github.com/libsdl-org/SDL/releases/download/release-$sdl/SDL3-devel-$sdl-mingw.tar.gz; mv $tar.part $tar; }
echo "$sum  $tar" | sha256sum -c -
tar -xzf $tar -C $b
s=$PWD/$b/SDL3-$sdl/x86_64-w64-mingw32

cmake -S . -B $b/make -DCMAKE_TOOLCHAIN_FILE="$PWD/packaging/windows.cmake" -DCMAKE_FIND_ROOT_PATH="$s;/usr/x86_64-w64-mingw32" \
    -DCMAKE_PREFIX_PATH="$s" -DCMAKE_BUILD_TYPE=Release -DKWOMO_FFMPEG=OFF
cmake --build $b/make -j "$(nproc)"

v=$(sed -n 's/^project(kwomo VERSION \([0-9.]*\) .*/\1/p' CMakeLists.txt)
name=kwomo_${v}_windows_x64
rm -rf $b/$name $b/$name.zip $b/tests
mkdir -p $b/$name $b/tests
cp $b/make/kwomo.exe $b/make/kwomo-script.exe $s/bin/SDL3.dll $b/$name
cp -r modules $b/$name/modules
rm -rf $b/$name/modules/ffmpeg                   # its source; there's no Windows build of it yet
cp LICENSE $b/$name/LICENSE.txt
cp assets/OFL.txt $b/$name/OFL.txt
cp $b/SDL3-$sdl/LICENSE.txt $b/$name/SDL3-LICENSE.txt
cp third_party/lua/LICENSE $b/$name/Lua-LICENSE.txt
x86_64-w64-mingw32-strip $b/$name/kwomo.exe $b/$name/kwomo-script.exe
cp $b/make/kwomo_tests.exe $b/make/kwomo-script-test.exe $s/bin/SDL3.dll $b/tests
cp -r $b/make/test-modules $b/tests/test-modules
(cd $b && zip -qr $name.zip $name)
ls -l $b/$name.zip
