#!/bin/sh
# Builds the Windows installer and zip on Linux: sh packaging/windows.sh
# On Debian or Ubuntu it needs cmake, make, curl, zip, nsis and g++-mingw-w64-x86-64-posix.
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
rm -rf $b/$name $b/$name.zip $b/${name}_setup.exe $b/tests
mkdir -p $b/$name $b/tests
cp $b/make/kwomo.exe $b/make/kwomo-script.exe $s/bin/SDL3.dll $b/$name
mkdir $b/$name/modules                       # the scripts, and the one built here; not the sources
cp -r modules/lyrics modules/fetch-lyrics modules/README.md $b/$name/modules
cp $b/make/modules/windows.dll $b/$name/modules
cp LICENSE $b/$name/LICENSE.txt
cp assets/OFL.txt $b/$name/OFL.txt
cp $b/SDL3-$sdl/LICENSE.txt $b/$name/SDL3-LICENSE.txt
cp third_party/lua/LICENSE $b/$name/Lua-LICENSE.txt
x86_64-w64-mingw32-strip $b/$name/kwomo.exe $b/$name/kwomo-script.exe $b/$name/modules/windows.dll
cp $b/make/kwomo_tests.exe $b/make/kwomo-script-test.exe $s/bin/SDL3.dll $b/tests
cp -r $b/make/test-modules $b/tests/test-modules
(cd $b && zip -qr $name.zip $name)

# The installer, and a list of what it has to take away again
(cd $b/$name && find . -type f | sort | sed 's|^\./||; s|/|\\|g; s|.*|Delete "$INSTDIR\\&"|'
 cd ../.. && cd $b/$name && find . -mindepth 1 -type d | sort -r | sed 's|^\./||; s|/|\\|g; s|.*|RMDir "$INSTDIR\\&"|') > $b/uninstall.nsh
makensis -V2 -WX -NOCD -DVERSION="$v" -DFROM="$PWD/$b/$name" -DLIST="$PWD/$b/uninstall.nsh" -DOUT="$PWD/$b/${name}_setup.exe" packaging/kwomo.nsi
ls -l $b/$name.zip $b/${name}_setup.exe
