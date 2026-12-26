#!/usr/bin/env bash
# Descent Quest: build the native side of the Quest app.
#
# Builds SDL2, PhysFS, SDL2_mixer, SDL2_image (PCX only), FluidSynth, the OpenXR
# loader, Steam Audio, dqvr and dqgl for Android (arm64), then D1X-Rebirth itself with
# Rebirth's own SCons build, cross-compiled with the Android NDK. The result
# lands in quest/engine/build-native/, where the Gradle project picks it up:
#   jniLibs/arm64-v8a/libSDL2.so   SDL2
#   jniLibs/arm64-v8a/libmain.so   D1X-Rebirth (SDLActivity loads "main")
#   jniLibs/arm64-v8a/libopenxr_loader.so   the Khronos OpenXR loader
#   jniLibs/arm64-v8a/libphonon.so  Steam Audio (sounds heard from where they
#                                  are: dqaudio loads it at run time)
#   sdl-java/                      SDL2's Java glue (org.libsdl.app)
#   assets/GeneralUser-GS.sf2      the music's SoundFont (build 108)
#   assets/licenses/               the licence texts (build 121)
#   assets/cockpit/                the 3D cockpit's model (build 122)
#
# Runs in GitHub Actions. Needs: an NDK, cmake, make, git, python3 + scons,
# pkg-config.

set -euo pipefail

SDL_TAG=release-2.32.10
PHYSFS_TAG=release-3.2.0
MIXER_TAG=release-2.8.2
IMAGE_TAG=release-2.8.12
FLUIDSYNTH_TAG=v2.6.3	# (build 108) the music synthesizer (General MIDI; build 107's libADLMIDI before)
# GeneralUser GS v2.0.3 (S. Christian Collins), the SoundFont the synthesizer
# plays the songs with, at a fixed revision, checked by hash; into the APK's
# assets (quest/engine/app/build.gradle.kts).
GUGS_REV=684543d5e5efaef08d02be50dcda8d552478fa60
GUGS_SHA256=9575028c7a1f589f5770fccc8cff2734566af40cd26ed836944e9a5152688cfe
OPENXR_TAG=release-1.1.65
# Steam Audio (Apache 2.0): the release's prebuilt libraries, checked by hash.
STEAMAUDIO_VERSION=4.8.1
STEAMAUDIO_SHA256=4a0aa5ec1176f38f0b0993a37c2259d9e86f27e22d5e24f83ec4c3cb9a1d5449
PLATFORM=${DQ_VR_PLATFORM:-quest}
if [ "$PLATFORM" = "go" ]; then
	API=25
	ABI=armeabi-v7a
	TRIPLE=armv7a-linux-androideabi
else
	API=29
	ABI=arm64-v8a
	TRIPLE=aarch64-linux-android
fi

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
if [ "$PLATFORM" = "go" ]; then
	OUT=$ROOT/quest/engine/build-native-go
else
	OUT=$ROOT/quest/engine/build-native
fi
SRC=$OUT/src
OBJ=$OUT/obj
DEPS=$OUT/deps
JOBS=$(nproc)

# --- NDK -------------------------------------------------------------------
NDK=${ANDROID_NDK_LATEST_HOME:-}
if [ -z "$NDK" ]; then
	NDK=$(ls -d "${ANDROID_HOME:?ANDROID_HOME not set}"/ndk/* | sort -V | tail -1)
fi
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
echo "NDK: $NDK"
"$TC/${TRIPLE}${API}-clang++" --version | head -1

mkdir -p "$SRC" "$OBJ" "$DEPS" "$OUT/jniLibs/$ABI"

fetch() { # name url tag
	if [ ! -d "$SRC/$1" ]; then
		git clone --quiet --depth 1 --branch "$3" "$2" "$SRC/$1"
	fi
}

fetch_commit() { # name url revision
	if [ ! -d "$SRC/$1" ]; then
		mkdir -p "$SRC/$1"
		git -C "$SRC/$1" init --quiet
		git -C "$SRC/$1" remote add origin "$2"
		git -C "$SRC/$1" fetch --quiet --depth 1 origin "$3"
		git -C "$SRC/$1" checkout --quiet FETCH_HEAD
	fi
}

cmake_android() { # source build [extra args...]
	local src=$1 build=$2
	shift 2
	cmake -S "$src" -B "$build" \
		-DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
		-DANDROID_ABI=$ABI \
		-DANDROID_PLATFORM=android-$API \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
		-DCMAKE_INSTALL_PREFIX="$DEPS" \
		-DCMAKE_FIND_ROOT_PATH="$DEPS" \
		"$@"
	cmake --build "$build" -j "$JOBS"
	cmake --install "$build"
}

# --- SDL2 ------------------------------------------------------------------
echo "::group::SDL2 ($SDL_TAG)"
fetch SDL2 https://github.com/libsdl-org/SDL.git "$SDL_TAG"
if [ "$PLATFORM" = "go" ]; then
	PATCH="$ROOT/quest/patches/SDL2-android-pbuffer.patch"
	if ! git -C "$SRC/SDL2" apply --reverse --check "$PATCH" >/dev/null 2>&1; then
		git -C "$SRC/SDL2" apply "$PATCH"
	fi
fi
cmake_android "$SRC/SDL2" "$OBJ/SDL2" \
	-DCMAKE_C_FLAGS="$([ "$PLATFORM" = "go" ] && printf -- '-DDQ_OCULUS_GO=1' || printf '')" \
	-DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF
cp "$DEPS/lib/libSDL2.so" "$OUT/jniLibs/$ABI/"
rm -rf "$OUT/sdl-java"
mkdir -p "$OUT/sdl-java"
cp -r "$SRC/SDL2/android-project/app/src/main/java/org" "$OUT/sdl-java/"
echo "::endgroup::"

# --- PhysFS ----------------------------------------------------------------
echo "::group::PhysFS ($PHYSFS_TAG)"
fetch physfs https://github.com/icculus/physfs.git "$PHYSFS_TAG"
cmake_android "$SRC/physfs" "$OBJ/physfs" \
	-DPHYSFS_BUILD_SHARED=OFF -DPHYSFS_BUILD_STATIC=ON -DPHYSFS_BUILD_TEST=OFF -DPHYSFS_BUILD_DOCS=OFF \
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON
echo "::endgroup::"

# --- SDL2_mixer: sound and music --------------------------------------------
# Static, with only the built-in decoders: OGG (the music add-ons), FLAC, MP3
# and WAV. No MIDI yet: Android has no system synthesizer.
echo "::group::SDL2_mixer ($MIXER_TAG)"
fetch SDL2_mixer https://github.com/libsdl-org/SDL_mixer.git "$MIXER_TAG"
cmake_android "$SRC/SDL2_mixer" "$OBJ/SDL2_mixer" \
	-DSDL2_DIR="$DEPS/lib/cmake/SDL2" \
	-DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	-DSDL2MIXER_VENDORED=OFF -DSDL2MIXER_SAMPLES=OFF -DSDL2MIXER_CMD=OFF \
	-DSDL2MIXER_VORBIS=STB \
	-DSDL2MIXER_FLAC=ON -DSDL2MIXER_FLAC_LIBFLAC=OFF -DSDL2MIXER_FLAC_DRFLAC=ON \
	-DSDL2MIXER_MP3=ON -DSDL2MIXER_MP3_MINIMP3=ON -DSDL2MIXER_MP3_MPG123=OFF \
	-DSDL2MIXER_MIDI=OFF -DSDL2MIXER_MOD=OFF -DSDL2MIXER_OPUS=OFF \
	-DSDL2MIXER_WAVPACK=OFF -DSDL2MIXER_GME=OFF
echo "::endgroup::"

# --- FluidSynth: the game's own music played live (build 108) ----------------
# A SoundFont synthesizer (LGPL 2.1+) for Descent's songs, made standard MIDI
# files as Rebirth's hmp2mid makes them (quest/engine/rebirth/dqmusic.cpp):
# static, from 2.6 without GLib (its C++11 OS layer), no audio drivers of its
# own (SDL_mixer's music hook takes the samples), no libsndfile (the SoundFont
# is SF2), no OpenMP, floats. Only the library is built (its command-line
# program is no use here); its headers copied by hand with the generated ones.
echo "::group::FluidSynth ($FLUIDSYNTH_TAG)"
if [ ! -d "$SRC/fluidsynth" ]; then
	git clone --quiet --depth 1 --branch "$FLUIDSYNTH_TAG" https://github.com/FluidSynth/fluidsynth.git "$SRC/fluidsynth"
	git -C "$SRC/fluidsynth" submodule update --init --depth 1 gcem
fi
cmake -S "$SRC/fluidsynth" -B "$OBJ/fluidsynth" \
	-DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
	-DANDROID_ABI=$ABI \
	-DANDROID_PLATFORM=android-$API \
	-DCMAKE_BUILD_TYPE=Release \
	-DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	-Dosal=cpp11 -Denable-floats=on -Denable-threads=on \
	-Denable-alsa=off -Denable-aufile=off -Denable-dbus=off -Denable-ipv6=off -Denable-jack=off \
	-Denable-ladspa=off -Denable-libsndfile=off -Denable-midishare=off -Denable-opensles=off \
	-Denable-oboe=off -Denable-network=off -Denable-oss=off -Denable-sdl3=off -Denable-pulseaudio=off \
	-Denable-pipewire=off -Denable-readline=off -Denable-openmp=off -Denable-native-dls=off \
	-Denable-signalsmith=off -Denable-systemd=off
cmake --build "$OBJ/fluidsynth" -j "$JOBS" --target libfluidsynth
mkdir -p "$DEPS/include/fluidsynth" "$DEPS/lib"
cp "$SRC/fluidsynth/include/fluidsynth/"*.h "$DEPS/include/fluidsynth/"
cp "$OBJ/fluidsynth/include/fluidsynth.h" "$DEPS/include/"
cp "$OBJ/fluidsynth/include/fluidsynth/version.h" "$DEPS/include/fluidsynth/"
cp "$OBJ/fluidsynth/src/libfluidsynth.a" "$DEPS/lib/"
echo "::endgroup::"

# --- GeneralUser GS: the SoundFont (build 108) ------------------------------
echo "::group::GeneralUser GS ($GUGS_REV)"
mkdir -p "$OUT/assets"
if [ ! -f "$OUT/assets/GeneralUser-GS.sf2" ]; then
	curl -fsSL --retry 3 -o "$OUT/assets/GeneralUser-GS.sf2" \
		"https://raw.githubusercontent.com/mrbumpy409/GeneralUser-GS/$GUGS_REV/GeneralUser-GS.sf2"
fi
echo "$GUGS_SHA256  $OUT/assets/GeneralUser-GS.sf2" | sha256sum -c -
echo "::endgroup::"

# --- SDL2_image: the PCX pictures --------------------------------------------
# Rebirth reads every picture (titles, briefings, menu and box backgrounds,
# the automap's frame, the score screen) with SDL_image's PCX loader; without
# it each is a black stand-in with a white border (build 76). Static, PCX
# only: no other format, no outside libraries.
echo "::group::SDL2_image ($IMAGE_TAG)"
fetch SDL2_image https://github.com/libsdl-org/SDL_image.git "$IMAGE_TAG"
cmake_android "$SRC/SDL2_image" "$OBJ/SDL2_image" \
	-DSDL2_DIR="$DEPS/lib/cmake/SDL2" \
	-DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	-DSDL2IMAGE_VENDORED=OFF -DSDL2IMAGE_SAMPLES=OFF -DSDL2IMAGE_TESTS=OFF \
	-DSDL2IMAGE_DEPS_SHARED=OFF -DSDL2IMAGE_BACKEND_STB=OFF \
	-DSDL2IMAGE_PCX=ON \
	-DSDL2IMAGE_AVIF=OFF -DSDL2IMAGE_BMP=OFF -DSDL2IMAGE_GIF=OFF -DSDL2IMAGE_JPG=OFF \
	-DSDL2IMAGE_JXL=OFF -DSDL2IMAGE_LBM=OFF -DSDL2IMAGE_PNG=OFF -DSDL2IMAGE_PNM=OFF \
	-DSDL2IMAGE_QOI=OFF -DSDL2IMAGE_SVG=OFF -DSDL2IMAGE_TGA=OFF -DSDL2IMAGE_TIF=OFF \
	-DSDL2IMAGE_WEBP=OFF -DSDL2IMAGE_XCF=OFF -DSDL2IMAGE_XPM=OFF -DSDL2IMAGE_XV=OFF
echo "::endgroup::"

# --- OpenXR loader ----------------------------------------------------------
echo "::group::OpenXR loader ($OPENXR_TAG)"
fetch openxr https://github.com/KhronosGroup/OpenXR-SDK.git "$OPENXR_TAG"
if [ "$PLATFORM" != "go" ]; then
	cmake_android "$SRC/openxr" "$OBJ/openxr" \
		-DBUILD_TESTS=OFF -DBUILD_CONFORMANCE_TESTS=OFF -DBUILD_API_LAYERS=OFF -DDYNAMIC_LOADER=ON
	cp "$(find "$OBJ/openxr" -name libopenxr_loader.so | head -1)" "$OUT/jniLibs/$ABI/"
fi
echo "::endgroup::"

# --- Steam Audio: sounds heard from where they are --------------------------
# Only its header (for dqvr) and its Android library (into the APK) are kept.
echo "::group::Steam Audio ($STEAMAUDIO_VERSION)"
if [ ! -f "$SRC/steamaudio/include/phonon.h" ]; then
	curl -sSL --retry 3 -o "$SRC/steamaudio.zip" \
		"https://github.com/ValveSoftware/steam-audio/releases/download/v$STEAMAUDIO_VERSION/steamaudio_$STEAMAUDIO_VERSION.zip"
	echo "$STEAMAUDIO_SHA256  $SRC/steamaudio.zip" | sha256sum -c -
	unzip -q -o "$SRC/steamaudio.zip" 'steamaudio/include/*' 'steamaudio/lib/android-armv8/*' 'steamaudio/lib/android-armv7/*' 'steamaudio/THIRDPARTY.md' -d "$SRC"
	rm -f "$SRC/steamaudio.zip"
fi
if [ "$PLATFORM" = "go" ]; then
	cp "$SRC/steamaudio/lib/android-armv7/libphonon.so" "$OUT/jniLibs/$ABI/"
else
	cp "$SRC/steamaudio/lib/android-armv8/libphonon.so" "$OUT/jniLibs/$ABI/"
fi
echo "::endgroup::"

# --- The 3D cockpit's model, into the APK (build 122) -------------------------
# The game's one 3D cockpit (quest/assets/cockpit/, its handover notes taken
# out of the file), read from the APK's assets (dqcockpit3d.inc).
echo "::group::cockpit model"
rm -rf "$OUT/assets/cockpit"
mkdir -p "$OUT/assets/cockpit"
cp "$ROOT"/quest/assets/cockpit/*.glb "$OUT/assets/cockpit/"
ls -la "$OUT/assets/cockpit"
echo "::endgroup::"

# --- Licence texts, into the APK (build 121) ----------------------------------
# The release's credits say the libraries' licences come with the download:
# each library's own text, from the source fetched above (Steam Audio's and
# GeneralUser GS's from their repositories at the same versions), in the
# APK's assets/licenses/.
echo "::group::licence texts"
LIC=$OUT/assets/licenses
rm -rf "$LIC"
mkdir -p "$LIC"
cp "$ROOT/COPYING.txt" "$LIC/DXX-Rebirth-and-Parallax.txt"
cp "$ROOT/GPL-3.txt" "$LIC/GPL-3.txt"
cp "$SRC/SDL2/LICENSE.txt" "$LIC/SDL2.txt"
cp "$SRC/SDL2_mixer/LICENSE.txt" "$LIC/SDL2_mixer.txt"
cp "$SRC/SDL2_image/LICENSE.txt" "$LIC/SDL2_image.txt"
cp "$SRC/physfs/LICENSE.txt" "$LIC/PhysFS.txt"
cp "$SRC/fluidsynth/LICENSE" "$LIC/FluidSynth-LGPL-2.1.txt"
if [ -f "$SRC/fluidsynth/gcem/LICENSE" ]; then cp "$SRC/fluidsynth/gcem/LICENSE" "$LIC/FluidSynth-gcem-Apache-2.0.txt"; fi
cp "$SRC/openxr/LICENSE" "$LIC/OpenXR-loader-Apache-2.0.txt"
cp "$SRC/openxr/LICENSES/MIT.txt" "$LIC/OpenXR-loader-MIT.txt"
cp "$SRC/openxr/LICENSES/LicenseRef-jsoncpp-public-domain.txt" "$LIC/OpenXR-loader-jsoncpp.txt"
cp "$SRC/steamaudio/THIRDPARTY.md" "$LIC/SteamAudio-THIRDPARTY.md"
curl -fsSL --retry 3 -o "$LIC/SteamAudio-Apache-2.0.txt" \
	"https://raw.githubusercontent.com/ValveSoftware/steam-audio/v$STEAMAUDIO_VERSION/LICENSE.md"
curl -fsSL --retry 3 -o "$LIC/GeneralUser-GS.txt" \
	"https://raw.githubusercontent.com/mrbumpy409/GeneralUser-GS/$GUGS_REV/documentation/LICENSE.txt"
cat > "$LIC/README.txt" <<'EOF'
DXX-Reality: licence texts

DXX-Reality is a modified version of DXX-Rebirth (changed in 2026). It keeps
DXX-Rebirth's licences: the GNU GPL version 3 with DXX-Rebirth's exception,
and Parallax's original source code licence, which allows non-commercial use
only (DXX-Rebirth-and-Parallax.txt, GPL-3.txt). It comes with no warranty.
Source code: github.com/spreadfirestudio/dxx-reality

The libraries it includes, each under its own licence:
  SDL2, SDL2_mixer, SDL2_image (zlib)    SDL2.txt, SDL2_mixer.txt, SDL2_image.txt
    (SDL2_mixer's stb_vorbis, dr_flac and minimp3 decoders: public domain / MIT-0, in their source)
  PhysFS (zlib)                          PhysFS.txt
  FluidSynth (LGPL 2.1 or later)         FluidSynth-LGPL-2.1.txt, FluidSynth-gcem-Apache-2.0.txt
  OpenXR loader (Apache 2.0 or MIT)      OpenXR-loader-*.txt
  Steam Audio (Apache 2.0)               SteamAudio-Apache-2.0.txt, SteamAudio-THIRDPARTY.md
  GeneralUser GS sound font              GeneralUser-GS.txt

No game data is included: you need your own copy of Descent.
EOF
ls -la "$LIC"
echo "::endgroup::"

# --- dqvr: OpenXR support ----------------------------------------------------
echo "::group::dqvr"
cmake_android "$ROOT/quest/engine/dqvr" "$OBJ/dqvr" \
	-DDQ_OPENXR_INCLUDE="$SRC/openxr/include" -DDQ_SDL2_INCLUDE="$DEPS/include/SDL2" \
	-DDQ_STEAMAUDIO_INCLUDE="$SRC/steamaudio/include" \
	-DDQ_OCULUS_GO="$([ "$PLATFORM" = "go" ] && printf 1 || printf 0)" \
	-DDQ_BUILD_NUMBER="${GITHUB_RUN_NUMBER:-0}" \
	-DDQ_RELEASE_VERSION="${DQ_RELEASE_VERSION:-}"
if [ "$PLATFORM" = "go" ]; then
	OVR_MOBILE_VERSION=1.35.0
	OVR_MOBILE_SHA256=e8d42a5a358debba21f3c2b16263e7dababedb03632206ab4e62a7cb8c1d1219
	OVR_MOBILE_ZIP="$SRC/ovr_sdk_mobile_$OVR_MOBILE_VERSION.zip"
	if [ ! -f "$OVR_MOBILE_ZIP" ]; then
		curl -fsSL --retry 3 -o "$OVR_MOBILE_ZIP" \
			"https://securecdn-dfw6-2.oculus.com/binaries/download/?id=3324204000975916"
	fi
	echo "$OVR_MOBILE_SHA256  $OVR_MOBILE_ZIP" | sha256sum -c -
	unzip -q -DD -o "$OVR_MOBILE_ZIP" \
		'VrApi/Include/*' "VrApi/Libs/Android/$ABI/Release/libvrapi.so" 'LICENSE.txt' \
		-d "$SRC/ovr-mobile"
	cmake_android "$ROOT/quest/engine/ovrgo" "$OBJ/ovrgo" \
		-DDQ_OPENXR_INCLUDE="$SRC/openxr/include" \
		-DDQ_VRAPI_INCLUDE="$SRC/ovr-mobile/VrApi/Include" \
		-DDQ_VRAPI_LIB_DIR="$SRC/ovr-mobile/VrApi/Libs/Android/$ABI/Release"
	cp "$OBJ/ovrgo/libopenxr_loader.so" "$OUT/jniLibs/$ABI/"
	cp "$SRC/ovr-mobile/VrApi/Libs/Android/$ABI/Release/libvrapi.so" "$OUT/jniLibs/$ABI/"
	cp "$SRC/ovr-mobile/LICENSE.txt" "$OUT/assets/licenses/Oculus-Mobile-SDK.txt"
fi
echo "::endgroup::"

# --- dqgl: OpenGL ES 1 emulation on OpenGL ES 3 -----------------------------
echo "::group::dqgl"
cmake_android "$ROOT/quest/engine/dqgl" "$OBJ/dqgl"
echo "::endgroup::"

# --- D1X-Rebirth -----------------------------------------------------------
echo "::group::D1X-Rebirth"
export PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig"
export PKG_CONFIG_PATH=
cd "$ROOT"
scons -j"$JOBS" \
	d1x=1 d2x=0 \
	sdl2=1 opengles=1 opengles_lib=GLESv3 egl_lib=EGL \
	words_need_alignment="$([ "$PLATFORM" = "go" ] && printf 1 || printf 0)" \
	sdlimage=1 sdlmixer=1 use_tracker=0 screenshot=none lto=0 \
	git_describe_version=0 git_status=0 \
	CXX="$TC/${TRIPLE}${API}-clang++" \
	CPPFLAGS="-DDXX_DESCENTQUEST=1" \
	CXXFLAGS="-fPIC -I$ROOT/quest/engine/compat -I$ROOT/quest/engine/dqvr -I$DEPS/include" \
	LINKFLAGS="-shared -Wl,-soname,libmain.so -static-libstdc++ -L$DEPS/lib" \
	LIBS="dqvr dqgl fluidsynth log dl z" \
	builddir="$OUT/obj/d1x/"
cp "$OUT/obj/d1x/d1x-rebirth/d1x-rebirth" "$OUT/jniLibs/$ABI/libmain.so"
echo "::endgroup::"

# --- Every name of ours in libmain.so defined (build 86) --------------------
# libmain.so is linked without --no-undefined (the system libraries' stubs
# for our API level lack a few names the headset has, and the C++ runtime's
# are resolved there too), so a function of ours declared but not defined,
# or defined where it isn't exported, only failed when the headset loaded
# the game (build 86: dqvr_set_cloaked inside a namespace; the game stuck
# on its loading screen). None of our names may be left undefined.
echo "::group::undefined names of ours"
undefined=$("$TC/llvm-nm" -D --undefined-only "$OUT/jniLibs/$ABI/libmain.so" | awk '{print $NF}' |
	grep -i -E 'descentquest|dqvr|dqgl|dqfx|dqaudio|^dq[a-z]*_' || true)
if [ -n "$undefined" ]; then
	echo "::error::libmain.so leaves names of ours undefined (the game would not load):"
	echo "$undefined" | sed 's/^/  /'
	exit 1
fi
echo "none"
echo "::endgroup::"

# --- A release's libraries stripped (release 1.0) ---------------------------
# release-build.yml sets DQ_STRIP=1: the libraries lose their debugging
# information (the APK much smaller; Gradle leaves them as they are). The
# test builds keep it.
if [ "${DQ_STRIP:-0}" = "1" ]; then
	echo "::group::stripping the libraries (a release)"
	for lib in "$OUT/jniLibs/$ABI"/*.so; do
		"$TC/llvm-strip" --strip-unneeded "$lib"
	done
	echo "::endgroup::"
fi

ls -l "$OUT/jniLibs/$ABI"
