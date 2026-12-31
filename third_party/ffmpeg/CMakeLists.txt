# Only the local audio demuxers and software decoders are needed. The source
# release travels with the application so offline and ARM builds use the same code.
include(ExternalProject)
find_program(DRIFT_MAKE NAMES gmake make REQUIRED)
set(ff_dir "${CMAKE_CURRENT_BINARY_DIR}/source")
set(ff_arch "")
if(DEFINED SP16_ARCH_FLAGS)
    # The armel sysroot predates the assert.h spelling for _Static_assert.
    # The minimal toolchain has only the cross compiler. No host utilities
    # are built by the library targets, but configure probes a host CC too.
    list(APPEND ff_arch --enable-cross-compile --target-os=linux --arch=arm
        --cross-prefix=arm-linux-gnueabi- --sysroot=${CMAKE_SYSROOT}
        --host-cc=${CMAKE_C_COMPILER}
        "--extra-cflags=${SP16_ARCH_FLAGS} -Dstatic_assert=_Static_assert" "--extra-ldflags=${SP16_ARCH_FLAGS}")
endif()
set(ff_targets "")
foreach(name avformat avcodec swresample avutil)
    list(APPEND ff_targets "${ff_dir}/lib${name}/lib${name}.a")
endforeach()
ExternalProject_Add(drift_audio_codecs
    URL "${CMAKE_CURRENT_SOURCE_DIR}/ffmpeg-9.0.2.tar.xz"
    URL_HASH SHA256=8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_DIR "${ff_dir}"
    BUILD_IN_SOURCE TRUE
    CONFIGURE_COMMAND ./configure --prefix=local --cc=${CMAKE_C_COMPILER} ${ff_arch}
        --disable-autodetect --disable-everything --disable-network
        --disable-programs --disable-doc --disable-debug --disable-x86asm
        --disable-avdevice --disable-avfilter --disable-swscale --enable-swresample
        --disable-shared --enable-static --enable-pic
        --enable-demuxer=mov,aac,asf,ogg
        --enable-parser=aac,vorbis,opus
        --enable-decoder=aac,alac,wmav1,wmav2,wmapro,wmalossless,vorbis,opus
    BUILD_COMMAND "${DRIFT_MAKE}" -j2 libavformat/libavformat.a libavcodec/libavcodec.a
        libswresample/libswresample.a libavutil/libavutil.a
    BUILD_BYPRODUCTS ${ff_targets}
    INSTALL_COMMAND "${DRIFT_MAKE}" install-headers)
add_library(drift_file_audio INTERFACE)
add_dependencies(drift_file_audio drift_audio_codecs)
# Exposing the source root would shadow the standard <version> header
# with the release's VERSION file on case-insensitive filesystems.
target_include_directories(drift_file_audio SYSTEM INTERFACE "${ff_dir}/local/include")
target_link_libraries(drift_file_audio INTERFACE ${ff_targets} m)
add_library(app::file_audio ALIAS drift_file_audio)
