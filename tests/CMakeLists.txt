function(add_rssguard_test TEST_TARGET)
  add_executable(${TEST_TARGET} ${ARGN})

  target_compile_definitions(${TEST_TARGET}
    PRIVATE
    RSSGUARD_DLLSPEC=Q_DECL_IMPORT
  )

  target_link_libraries(${TEST_TARGET}
    PRIVATE
    Qt${QT_VERSION_MAJOR}::Test
    rssguard
  )

  if(WIN32)
    set(TEST_EXTRA_PATH "")
    set(TEST_PLATFORM "offscreen")
    if(QT_VERSION_MAJOR EQUAL 5 AND NOT TARGET Qt5::QOffscreenIntegrationPlugin AND TARGET Qt5::QMinimalIntegrationPlugin)
      set(TEST_PLATFORM "minimal")
    endif()

    if(TEST_TARGET STREQUAL "test_zoom" AND QT_VERSION_MAJOR EQUAL 5)
      # Qt 5's Windows WebEngine profile cannot initialize with the offscreen plugin.
      set(TEST_PLATFORM "windows")
    endif()

    if(TEST_TARGET STREQUAL "test_mediawikiparser" OR TEST_TARGET STREQUAL "test_feedicons" OR
       TEST_TARGET STREQUAL "test_feedparser" OR TEST_TARGET STREQUAL "benchmark_feedparser" OR
       TEST_TARGET STREQUAL "test_feedvalidators" OR TEST_TARGET STREQUAL "test_feeddeletion" OR
       TEST_TARGET STREQUAL "test_feedcloning" OR TEST_TARGET STREQUAL "test_feedliststates")
      set(TEST_EXTRA_PATH "$<TARGET_FILE_DIR:rssguard-standard>$<SEMICOLON>${CMAKE_SOURCE_DIR}/resources/scripts/libmpv$<SEMICOLON>")
    elseif(TEST_TARGET STREQUAL "test_styleditemdelegate" OR TEST_TARGET STREQUAL "test_zoom" OR
           TEST_TARGET STREQUAL "test_labelsmenu" OR TEST_TARGET STREQUAL "test_cookies" OR
           TEST_TARGET STREQUAL "test_filteringresults" OR TEST_TARGET STREQUAL "test_sqlitevacuum" OR
           TEST_TARGET STREQUAL "test_articlepreview" OR TEST_TARGET STREQUAL "test_externaltool" OR
           TEST_TARGET STREQUAL "test_externaltoolsettings" OR TEST_TARGET STREQUAL "test_filtermatchmode" OR
           TEST_TARGET STREQUAL "test_articlesorting" OR TEST_TARGET STREQUAL "test_commandsearch" OR
           TEST_TARGET STREQUAL "test_searchlistpopup" OR TEST_TARGET STREQUAL "test_windowdimming")
      set(TEST_EXTRA_PATH "${CMAKE_SOURCE_DIR}/resources/scripts/libmpv$<SEMICOLON>")
    endif()

    add_test(NAME ${TEST_TARGET}
      COMMAND ${CMAKE_COMMAND} -E env
        "QT_QPA_PLATFORM=${TEST_PLATFORM}"
        "PATH=${TEST_EXTRA_PATH}$<TARGET_FILE_DIR:rssguard>$<SEMICOLON>$<TARGET_FILE_DIR:Qt${QT_VERSION_MAJOR}::Core>$<SEMICOLON>$ENV{PATH}"
        $<TARGET_FILE:${TEST_TARGET}>
    )
  else()
    add_test(NAME ${TEST_TARGET}
      COMMAND ${CMAKE_COMMAND} -E env
        "QT_QPA_PLATFORM=offscreen"
        $<TARGET_FILE:${TEST_TARGET}>
    )
  endif()
endfunction()

if(ENABLE_TESTING)
  message(STATUS "Enabling unit tests.")

  add_test(NAME test_article_extractor COMMAND "${GO_EXECUTABLE}" test -count=1 ./...)
  set_tests_properties(test_article_extractor PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/resources/scripts/standalone/article-extractor"
    TIMEOUT 120)

  add_subdirectory(dynamic-shortcuts)

  add_rssguard_test(test_globals
    definitions/test_globals.cpp
  )

  add_rssguard_test(test_textfactory
    miscellaneous/test_textfactory.cpp
  )

  add_rssguard_test(test_xmlencodingdetector
    miscellaneous/test_xmlencodingdetector.cpp
  )

  add_rssguard_test(test_domdocument
    miscellaneous/test_domdocument.cpp
  )

  add_rssguard_test(test_iconfactory
    miscellaneous/test_iconfactory.cpp
  )

  # ExternalTool is internal and has no Windows DLL exports.
  add_rssguard_test(test_externaltool
    miscellaneous/test_externaltool.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/externaltool.cpp
  )

  add_rssguard_test(test_externaltoolsettings
    gui/test_externaltoolsettings.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/settings/settingsbrowsermail.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/settings/settingsbrowsermail.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/settings/settingspanel.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/settings/settingspanel.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/externaltool.cpp
  )
  target_include_directories(test_externaltoolsettings PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_externaltoolsettings PROPERTIES TIMEOUT 60)

  add_rssguard_test(test_iofactory
    miscellaneous/test_iofactory.cpp
  )

  add_rssguard_test(test_settings
    miscellaneous/test_settings.cpp
  )

  add_rssguard_test(test_applicationdiagnostics
    miscellaneous/test_applicationdiagnostics.cpp
  )

  add_rssguard_test(test_httpresponse
    network-web/test_httpresponse.cpp
  )

  foreach(fixture current previous mismatched missing)
    add_library(test_plugin_${fixture} MODULE plugins/fixture.cpp)
    target_link_libraries(test_plugin_${fixture} PRIVATE Qt${QT_VERSION_MAJOR}::Widgets)
    target_include_directories(test_plugin_${fixture} PRIVATE ${CMAKE_SOURCE_DIR}/src/librssguard)
    target_compile_definitions(test_plugin_${fixture} PRIVATE RSSGUARD_DLLSPEC=
      TEST_PLUGIN_METADATA="${CMAKE_CURRENT_SOURCE_DIR}/plugins/${fixture}.json")
  endforeach()
  add_rssguard_test(test_pluginfactory miscellaneous/test_pluginfactory.cpp)
  target_compile_definitions(test_pluginfactory PRIVATE
    TEST_PLUGIN_CURRENT="$<TARGET_FILE:test_plugin_current>"
    TEST_PLUGIN_PREVIOUS="$<TARGET_FILE:test_plugin_previous>"
    TEST_PLUGIN_MISMATCHED="$<TARGET_FILE:test_plugin_mismatched>"
    TEST_PLUGIN_MISSING="$<TARGET_FILE:test_plugin_missing>")
  add_dependencies(test_pluginfactory test_plugin_current test_plugin_previous test_plugin_mismatched test_plugin_missing)

  add_rssguard_test(test_oauthloopback
    network-web/test_oauthloopback.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/network-web/httpserver.cpp
  )
  set_tests_properties(test_oauthloopback PROPERTIES TIMEOUT 60)

  # CookieJar and AutoSaver are internal classes without Windows DLL exports.
  add_rssguard_test(test_cookies
    network-web/test_cookies.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/network-web/cookiejar.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/autosaver.cpp
  )
  set_tests_properties(test_cookies PROPERTIES
    ENVIRONMENT "QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
    TIMEOUT 60)

  add_rssguard_test(test_webfactory
    network-web/test_webfactory.cpp
  )

  add_rssguard_test(test_message
    core/test_message.cpp
  )

  add_rssguard_test(test_zoom
    gui/test_zoom.cpp
  )
  set_tests_properties(test_zoom PROPERTIES
    ENVIRONMENT "QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
    TIMEOUT 120)
  if(WEB_ARTICLE_VIEWER_WEBENGINE)
    set(ZOOM_TEST_PLATFORM "offscreen")
    if(QT_VERSION_MAJOR EQUAL 5)
      if(WIN32)
        set(ZOOM_TEST_PLATFORM "windows")
      elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Qt 5's WebEngine view needs an X11 OpenGL context; CI provides it through Xvfb.
        set(ZOOM_TEST_PLATFORM "xcb")
      endif()
    endif()
    if(WIN32)
      add_test(NAME test_zoom_webengine
        COMMAND ${CMAKE_COMMAND} -E env
          "QT_QPA_PLATFORM=${ZOOM_TEST_PLATFORM}"
          "PATH=${CMAKE_SOURCE_DIR}/resources/scripts/libmpv$<SEMICOLON>$<TARGET_FILE_DIR:rssguard>$<SEMICOLON>$<TARGET_FILE_DIR:Qt${QT_VERSION_MAJOR}::Core>$<SEMICOLON>$ENV{PATH}"
          $<TARGET_FILE:test_zoom>)
    else()
      add_test(NAME test_zoom_webengine
        COMMAND ${CMAKE_COMMAND} -E env
          "QT_QPA_PLATFORM=${ZOOM_TEST_PLATFORM}"
          $<TARGET_FILE:test_zoom>)
    endif()
    set_tests_properties(test_zoom_webengine PROPERTIES
      ENVIRONMENT "RSSGUARD_TEST_WEBENGINE=1;QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
      TIMEOUT 120)
  endif()

  add_rssguard_test(test_styleditemdelegate
    gui/test_styleditemdelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/styleditemdelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/styleditemdelegate.h
  )
  if(WIN32)
    set_tests_properties(test_styleditemdelegate PROPERTIES
      ENVIRONMENT "QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
  endif()

  add_rssguard_test(test_commandsearch
    gui/test_commandsearch.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/commandsearch.cpp
  )
  add_rssguard_test(test_searchlistpopup gui/test_searchlistpopup.cpp)
  add_rssguard_test(test_windowdimming
    gui/test_windowdimming.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/windowdimming.cpp
  )

  add_rssguard_test(test_sqlitevacuum database/test_sqlitevacuum.cpp)
  set_tests_properties(test_sqlitevacuum PROPERTIES TIMEOUT 60)

  add_rssguard_test(test_databasequeries
    database/test_databasequeries.cpp
  )

  # Driver classes are internal and have no Windows DLL exports.
  add_rssguard_test(test_databasescripts
    database/test_databasescripts.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/database/sqlitedriver.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/database/sqlitedriver.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/database/mariadbdriver.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/database/mariadbdriver.h
  )
  set_tests_properties(test_databasescripts PROPERTIES TIMEOUT 120)

  add_rssguard_test(test_mariadbinserts database/test_mariadbinserts.cpp)
  set_tests_properties(test_mariadbinserts PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

  # Exercise the actual JavaScript wrappers and persistence using an isolated DB.
  add_rssguard_test(test_filtering
    filtering/test_filtering.cpp
    filtering/guinotificationstub.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/applicationpaths.cpp
  )
  set_tests_properties(test_filtering PROPERTIES TIMEOUT 60)

  # Exercise HTTP helpers of filtering "utils" object against local HTTP server.
  add_rssguard_test(test_filterhttp
    filtering/test_filterhttp.cpp
    filtering/guinotificationstub.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/applicationpaths.cpp
  )
  set_tests_properties(test_filterhttp PROPERTIES TIMEOUT 60)

  add_rssguard_test(test_filteringresults
    gui/test_filteringresults.cpp
    filtering/guinotificationstub.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/messagesforfiltersmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/messagesforfiltersmodel.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filterobjects.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/filtering/filteringsystem.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/miscellaneous/applicationpaths.cpp
  )
  set_tests_properties(test_filteringresults PROPERTIES
    ENVIRONMENT "QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
    TIMEOUT 120)

  add_rssguard_test(test_articlepreview
    gui/test_articlepreview.cpp
  )
  target_include_directories(test_articlepreview PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_articlepreview PROPERTIES TIMEOUT 60)
  if(WEB_ARTICLE_VIEWER_WEBENGINE)
    if(WIN32)
      add_test(NAME test_articlepreview_webengine
        COMMAND ${CMAKE_COMMAND} -E env
          "QT_QPA_PLATFORM=${ZOOM_TEST_PLATFORM}"
          "PATH=${CMAKE_SOURCE_DIR}/resources/scripts/libmpv$<SEMICOLON>$<TARGET_FILE_DIR:rssguard>$<SEMICOLON>$<TARGET_FILE_DIR:Qt${QT_VERSION_MAJOR}::Core>$<SEMICOLON>$ENV{PATH}"
          $<TARGET_FILE:test_articlepreview> defaultBrowserWarmup fullPageHtmlUsesItsOwnDocument
          offersBinaryArticleLinks cancelDownloadDestination cancelDownloadTransfer)
    else()
      add_test(NAME test_articlepreview_webengine
        COMMAND ${CMAKE_COMMAND} -E env
          "QT_QPA_PLATFORM=${ZOOM_TEST_PLATFORM}"
          $<TARGET_FILE:test_articlepreview> defaultBrowserWarmup fullPageHtmlUsesItsOwnDocument
          offersBinaryArticleLinks cancelDownloadDestination cancelDownloadTransfer)
    endif()
    set_tests_properties(test_articlepreview_webengine PROPERTIES
      ENVIRONMENT "RSSGUARD_TEST_WEBENGINE=1;QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
      TIMEOUT 120)
  endif()

  add_rssguard_test(test_filtermatchmode gui/test_filtermatchmode.cpp)
  target_include_directories(test_filtermatchmode PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_filtermatchmode PROPERTIES TIMEOUT 120)

  add_rssguard_test(test_articlesorting
    gui/test_articlesorting.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/core/messagesmodelsqllayer.cpp
  )
  target_include_directories(test_articlesorting PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_articlesorting PROPERTIES TIMEOUT 120)

  add_rssguard_test(test_feeddeletion gui/test_feeddeletion.cpp)
  add_dependencies(test_feeddeletion rssguard-standard)
  target_compile_definitions(test_feeddeletion PRIVATE TEST_STANDARD_PLUGIN="$<TARGET_FILE:rssguard-standard>")
  target_include_directories(test_feeddeletion PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_feeddeletion PROPERTIES
    ENVIRONMENT "QT_OPENGL=software;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu"
    TIMEOUT 120)

  add_rssguard_test(test_feedcloning gui/test_feedcloning.cpp)
  add_dependencies(test_feedcloning rssguard-standard)
  target_compile_definitions(test_feedcloning PRIVATE TEST_STANDARD_PLUGIN="$<TARGET_FILE:rssguard-standard>")
  target_include_directories(test_feedcloning PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_feedcloning PROPERTIES TIMEOUT 120)

  add_rssguard_test(test_feedliststates gui/test_feedliststates.cpp)
  add_dependencies(test_feedliststates rssguard-standard)
  target_compile_definitions(test_feedliststates PRIVATE TEST_STANDARD_PLUGIN="$<TARGET_FILE:rssguard-standard>")
  target_include_directories(test_feedliststates PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_feedliststates PROPERTIES TIMEOUT 120)

  # These GUI classes are internal to the library and have no Windows DLL exports.
  add_rssguard_test(test_labelsmenu
    gui/test_labelsmenu.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/labelsmenu.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/labelsmenu.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/scrollablemenu.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/scrollablemenu.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/nonclosablemenu.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/reusable/nonclosablemenu.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/messagepreviewer.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/messagepreviewer.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/itemdetails.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/itemdetails.h
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/tabcontent.cpp
    ${CMAKE_SOURCE_DIR}/src/librssguard/gui/tabcontent.h
  )
  target_include_directories(test_labelsmenu PRIVATE ${CMAKE_BINARY_DIR}/src/librssguard)
  set_tests_properties(test_labelsmenu PROPERTIES TIMEOUT 60)

  # Feeds which wait for their host must not hold fetch threads or delay stopping.
  add_rssguard_test(test_feedfetchspacing core/test_feedfetchspacing.cpp)
  set_tests_properties(test_feedfetchspacing PROPERTIES TIMEOUT 120)

  add_rssguard_test(test_feedvalidators
    standard/test_feedvalidators.cpp
  )
  add_dependencies(test_feedvalidators rssguard-standard)
  target_compile_definitions(test_feedvalidators PRIVATE TEST_STANDARD_PLUGIN="$<TARGET_FILE:rssguard-standard>")
  target_include_directories(test_feedvalidators PRIVATE ${CMAKE_SOURCE_DIR}/src)
  set_tests_properties(test_feedvalidators PROPERTIES TIMEOUT 60)

  add_rssguard_test(test_mediawikiparser
    standard/test_mediawikiparser.cpp
  )
  target_link_libraries(test_mediawikiparser PRIVATE rssguard-standard)
  target_include_directories(test_mediawikiparser PRIVATE ${CMAKE_SOURCE_DIR}/src/librssguard-standard)
  set_target_properties(test_mediawikiparser PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/src/librssguard-standard)

  add_rssguard_test(test_feedparser
    standard/test_feedparser.cpp
  )
  target_link_libraries(test_feedparser PRIVATE rssguard-standard)
  target_include_directories(test_feedparser PRIVATE ${CMAKE_SOURCE_DIR}/src/librssguard-standard)
  set_target_properties(test_feedparser PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/src/librssguard-standard)

  add_rssguard_test(test_feedicons
    standard/test_feedicons.cpp
  )
  target_link_libraries(test_feedicons PRIVATE rssguard-standard)
  target_include_directories(test_feedicons PRIVATE ${CMAKE_SOURCE_DIR}/src/librssguard-standard)
  set_target_properties(test_feedicons PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/src/librssguard-standard)
  set_tests_properties(test_feedicons PROPERTIES TIMEOUT 60)
endif()

if(ENABLE_BENCHMARKS)
  message(STATUS "Enabling benchmarks.")

  add_rssguard_test(benchmark_textfactory
    benchmarks/benchmark_textfactory.cpp
  )

  set_tests_properties(benchmark_textfactory PROPERTIES LABELS "benchmark")

  add_rssguard_test(benchmark_feedparser
    benchmarks/benchmark_feedparser.cpp
  )
  target_link_libraries(benchmark_feedparser PRIVATE rssguard-standard)
  target_include_directories(benchmark_feedparser PRIVATE ${CMAKE_SOURCE_DIR}/src/librssguard-standard)
  set_target_properties(benchmark_feedparser PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/src/librssguard-standard)
  set_tests_properties(benchmark_feedparser PROPERTIES LABELS "benchmark")
endif()
