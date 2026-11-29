# Spotify ConnectU's /vol/content on top of what the web app build packs: the screensaver's logo, and
# the Menu icon and boot screens from branding/, which make_branding.py builds from assets/. dev.html
# and the fake bridge in data/web are for the Mac, so they come back out.
file(REMOVE "${CONTENT_DIR}/${APP_FOLDER}/dev.html" "${CONTENT_DIR}/${APP_FOLDER}/fake-bridge.js")
configure_file("${APP_DIR}/assets/logo-on-white-or-dark.png" "${CONTENT_DIR}/screensaver-logo.png" COPYONLY)
set(APP_ICON "${APP_DIR}/branding/icon.png")
set(APP_TVSPLASH "${APP_DIR}/branding/boot-tv.png")
set(APP_DRCSPLASH "${APP_DIR}/branding/boot-drc.png")
# The page uses no Intl, so it packs ICU's lean data, which reads about 1.3 MiB less at start.
# -DICU_DATA_LEAN=OFF packs the full data.
if(NOT DEFINED CACHE{ICU_DATA_LEAN})
    set(ICU_DATA_LEAN ON CACHE BOOL "Pack ICU data without the trees in icu/lean.txt")
endif()
