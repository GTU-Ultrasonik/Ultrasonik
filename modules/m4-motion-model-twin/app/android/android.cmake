# The phone app for Android: libm4_app.so and from it m4_app.apk. No Gradle and no Java code.
# The desktop build comes first, because the contract's tables are made by a program that has to run
# on this computer.

set(M4_TABLES ${M4_DIR}/build/contract_tables)
if(NOT EXISTS ${M4_TABLES}/uc_tables.c)
  message(FATAL_ERROR "First run:  cmake --preset default  and  cmake --build --preset default --target m4_contract")
endif()

include(FetchContent)
set(PLATFORM Android CACHE STRING "" FORCE)
set(OPENGL_VERSION "ES 3.0" CACHE STRING "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib URL ${M4_RAYLIB_ARCHIVE} URL_HASH SHA256=${M4_RAYLIB_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SYSTEM)
FetchContent_MakeAvailable(raylib)
target_compile_options(raylib PRIVATE -w)
# raylib calls an extension that many phones do not have; OpenGL ES 3 itself has the same function.
target_compile_definitions(raylib PRIVATE glDrawBuffersEXT=glDrawBuffers)
# raylib 5.5 asks Android for OpenGL ES 2 even when it is built for ES 3.
set(BACKEND ${raylib_SOURCE_DIR}/src/platforms/rcore_android.c)
file(READ ${BACKEND} TEXT)
string(REPLACE "EGL_CONTEXT_CLIENT_VERSION, 2," "EGL_CONTEXT_CLIENT_VERSION, 3," TEXT "${TEXT}")
file(WRITE ${BACKEND} "${TEXT}")

add_library(m4_app SHARED ${M4_APP_SOURCES}
  contract/uc_json.c contract/uc_msg.c contract/uc_files.c ${M4_TABLES}/uc_tables.c)
target_include_directories(m4_app PRIVATE src twin app contract ${M4_TABLES}
  ${ANDROID_NDK}/sources/android/native_app_glue)
target_compile_definitions(m4_app PRIVATE M4_MODULE_DIR="")
target_link_libraries(m4_app PRIVATE raylib GLESv3)
target_link_options(m4_app PRIVATE -u ANativeActivity_onCreate -Wl,-z,max-page-size=16384)

add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/m4_app.apk
  COMMAND ${CMAKE_COMMAND} -DSDK=$ENV{ANDROID_HOME} -DMODULE=${M4_DIR} -DABI=${ANDROID_ABI}
          -DLIBRARY=$<TARGET_FILE:m4_app> -DOUT=${CMAKE_BINARY_DIR}/m4_app.apk
          -P ${M4_DIR}/app/android/pack.cmake
  DEPENDS m4_app app/android/pack.cmake app/android/AndroidManifest.xml config/dimension_sheet.json
  COMMENT "Packing m4_app.apk")
add_custom_target(apk ALL DEPENDS ${CMAKE_BINARY_DIR}/m4_app.apk)
