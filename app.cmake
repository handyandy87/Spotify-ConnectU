# What Spotify ConnectU adds to the web app build in mk/webapp: the console's half in src/console,
# nn_olv as a launch import, so the Miiverse post screen reaches the revival, and its own code area
# budgets.
file(GLOB CONSOLE_SOURCES CONFIGURE_DEPENDS "${APP_DIR}/src/console/*.cpp")
target_sources(${APP_NAME} PRIVATE ${CONSOLE_SOURCES})
target_include_directories(${APP_NAME} PRIVATE "${DEVKITPRO}/portlibs/ppc/include")
include("${ENGINE_DIR}/olv-import/olv-import.cmake")
biscotti_olv_import(${APP_NAME})
# The linked size rounded up, plus 1.0 MiB, then 1.0 less for the OpenSSL and SQLite cuts and JSC's
# cold directories at -Os, which ffmpeg_set gives back when they're off. The regexp JIT takes about
# 0.15 MiB of it, and the baseline JIT about 1.4 more. Raising one past 58 needs a look at what grew.
set(CODEAREA_BUDGET_MIB 51.2)
set(CODEAREA_JIT_BUDGET_MIB 51.4)
set(CODEAREA_DFG_BUDGET_MIB 56.0)
