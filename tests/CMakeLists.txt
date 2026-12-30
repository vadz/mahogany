# CMakeLists.txt for Mahogany unit tests
#
# The tests only use the code which doesn't depend on the GUI or the rest of
# the application, so they compile the sources they need directly instead of
# linking with the main executable.

add_executable(mtests
  main.cpp
  AdbMessageTest.cpp
  AdbMigrateTest.cpp
  AdbSQLiteStoreTest.cpp
  AdbSyncTest.cpp
  AdbVCardTest.cpp
  CClientStubs.cpp
  MimeDecodeTest.cpp
  VCardTest.cpp

  ${CMAKE_SOURCE_DIR}/src/adb/AdbEntryMetadata.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/AdbMessage.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/AdbMigrate.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/AdbSQLiteStore.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/AdbSync.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/AdbVCard.cpp
  ${CMAKE_SOURCE_DIR}/src/adb/VCard.cpp
  ${CMAKE_SOURCE_DIR}/src/classes/MObject.cpp
  ${CMAKE_SOURCE_DIR}/src/mail/MimeDecode.cpp
)

target_include_directories(mtests
  PRIVATE
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_SOURCE_DIR}/include
)

target_link_libraries(mtests
  PRIVATE
    Catch2::Catch2
    mahogany_imap
    mahogany_sqlite3
    ${wxWidgets_LIBRARIES}
)

if(WIN32)
  target_compile_definitions(mtests PRIVATE
    WIN32
    _UNICODE
    UNICODE
  )
endif()

if(IS_GCC_LIKE)
  # c-client headers use C++ alternative operator names as identifiers.
  target_compile_options(mtests PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-operator-names>
  )
endif()

add_test(NAME mtests COMMAND mtests)
