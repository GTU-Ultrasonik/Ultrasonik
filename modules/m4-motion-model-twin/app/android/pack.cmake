# Packs the library and the app's files into a signed APK with the tools of the Android SDK.
#   cmake -DSDK=... -DMODULE=... -DABI=... -DLIBRARY=... -DOUT=....apk -P pack.cmake
cmake_minimum_required(VERSION 3.20)

file(GLOB TOOLS ${SDK}/build-tools/*)
file(GLOB PLATFORMS ${SDK}/platforms/android-*)
list(SORT TOOLS COMPARE NATURAL ORDER DESCENDING)
list(SORT PLATFORMS COMPARE NATURAL ORDER DESCENDING)
if(NOT TOOLS OR NOT PLATFORMS)
  message(FATAL_ERROR "ANDROID_HOME must name an Android SDK with build-tools and a platform")
endif()
list(GET PLATFORMS 0 PLATFORM)
foreach(TOOL aapt zipalign apksigner)
  find_program(${TOOL} NAMES ${TOOL} ${TOOL}.bat PATHS ${TOOLS} NO_DEFAULT_PATH REQUIRED)
endforeach()
find_program(keytool keytool HINTS $ENV{JAVA_HOME}/bin REQUIRED)

get_filename_component(WORK ${OUT} DIRECTORY)
set(WORK ${WORK}/apk)
file(REMOVE_RECURSE ${WORK})
file(COPY ${LIBRARY} DESTINATION ${WORK}/files/lib/${ABI})
file(COPY ${MODULE}/config/dimension_sheet.json DESTINATION ${WORK}/assets/config)
file(COPY ${MODULE}/twin/fonts DESTINATION ${WORK}/assets/twin)

function(run)
  execute_process(COMMAND ${ARGN} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

run(${aapt} package -f -M ${MODULE}/app/android/AndroidManifest.xml -I ${PLATFORM}/android.jar
    --min-sdk-version 26 --target-sdk-version 35 -A ${WORK}/assets -F ${WORK}/raw.apk ${WORK}/files)
run(${zipalign} -f 4 ${WORK}/raw.apk ${WORK}/aligned.apk)
# A key for trying the app out, made once per build folder. Android refuses an update with another
# key: then the old app has to be removed from the phone first.
set(KEY ${OUT}.keystore)
if(NOT EXISTS ${KEY})
  run(${keytool} -genkeypair -keystore ${KEY} -storepass android -keypass android -alias app
      -keyalg RSA -keysize 2048 -validity 10000 -dname CN=Ultrasonik)
endif()
run(${apksigner} sign --ks ${KEY} --ks-pass pass:android --out ${OUT} ${WORK}/aligned.apk)
message(STATUS "Written: ${OUT}")
