set -eu
docker --context colima run --rm -v "$PWD":/work -w /work freesp16-host:1 sh -eu -c '
mkdir -p build/fx
ulimit -s 65536
cat > build/fx/selection.cmake << "END"
function(focused_fx)
  get_target_property(unit tests_app SOURCES)
  list(FILTER unit INCLUDE REGEX "/test_(device_rack|fx_eq_touch|fx_filter_touch|fx_delay_kill|fx_touch_surface|fx_live)\\.cpp$")
  set_property(TARGET tests_app PROPERTY SOURCES "${unit}")
  get_target_property(snap tests_snapshot SOURCES)
  list(FILTER snap INCLUDE REGEX "/(Snapshot|test_fx_[a-z_]+|test_track_fx[12])\\.cpp$")
  set_property(TARGET tests_snapshot PROPERTY SOURCES "${snap}")
endfunction()
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  cmake_language(DEFER CALL focused_fx)
endif()
END
cmake --preset headless -B build/fx -DAPP_SANITIZERS=OFF -DCMAKE_CXX_FLAGS_DEBUG=-g0 -DCMAKE_C_FLAGS_DEBUG=-g0 -DCMAKE_PROJECT_INCLUDE=/work/build/fx/selection.cmake >build/fx/config.log 2>&1 || { tail -40 build/fx/config.log; exit 1; }
cmake --build build/fx --target tests_snapshot tests_app -j2 >build/fx/compile.log 2>&1 || { tail -55 build/fx/compile.log; exit 1; }
cd build/fx
tests/tests_app "[fx-touch-surface],the rack lowers*,every theme gives*,[touch-gallery]" >stock.log 2>&1 || { tail -48 stock.log; exit 1; }
tail -4 stock.log
status=0
tests/tests_snapshot "[fx],snapshot.track_fx*" >snap.log 2>&1 || status=1
tests/tests_app "[fx-touch-surface],[fx],[eq-touch],[filter-touch],the rack lowers*,every theme gives*" >app.log 2>&1 || status=1
tail -35 snap.log
tail -50 app.log
exit "$status"
'
