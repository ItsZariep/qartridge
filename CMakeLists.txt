cmake_minimum_required(VERSION 3.19)
project(qartridge VERSION 0.1.0 LANGUAGES CXX)

if(MSVC)
	set(CMAKE_CXX_STANDARD 20)
else()
	set(CMAKE_CXX_STANDARD 17)
endif()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network LinguistTools)

file(GLOB RUNNER_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/src/runners/*.cpp"
)

add_executable(qartridge
	src/downloader.cpp
	src/gamepad.cpp
	src/logs.cpp
	src/main.cpp
	src/mainwindow.cpp
	src/settings.cpp
	src/sgdb.cpp
	${RUNNER_SOURCES}
)

set_target_properties(qartridge PROPERTIES WIN32_EXECUTABLE TRUE)

# windows ico
set(APP_ICO "${CMAKE_CURRENT_SOURCE_DIR}/src/qartridge.ico")
if(WIN32 AND EXISTS "${APP_ICO}")
	file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/qartridge.rc" "IDI_ICON1 ICON \"${APP_ICO}\"\n")
	target_sources(qartridge PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/qartridge.rc")
endif()

qt_add_translations(qartridge
	TS_FILES
		i18n/qartridge_es.ts
)

target_include_directories(qartridge PRIVATE src)
target_link_libraries(qartridge PRIVATE Qt6::Widgets Qt6::Network)
target_compile_definitions(qartridge PRIVATE QARTRIDGE_VERSION_STRING="${PROJECT_VERSION}")

# windows packages
if(WIN32)
	set(QARTRIDGE_DIST "${CMAKE_CURRENT_SOURCE_DIR}/dist" CACHE PATH "Deployed files to package")
	install(DIRECTORY "${QARTRIDGE_DIST}/" DESTINATION .)

	set(CPACK_PACKAGE_NAME "Qartridge")
	set(CPACK_PACKAGE_VENDOR "Qartridge")
	set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
	set(CPACK_PACKAGE_FILE_NAME "qartridge-windows-x64")
	set(CPACK_PACKAGE_INSTALL_DIRECTORY "Qartridge")
	set(CPACK_PACKAGE_EXECUTABLES "qartridge;Qartridge")
	set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
	set(CPACK_VERBATIM_VARIABLES ON)

	set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
	set(CPACK_NSIS_INSTALLED_ICON_NAME "qartridge.exe")
	set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
	if(EXISTS "${APP_ICO}")
		set(CPACK_NSIS_MUI_ICON "${APP_ICO}")
		set(CPACK_NSIS_MUI_UNIICON "${APP_ICO}")
	endif()

	file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/installer/welcome.bmp" NSIS_WELCOME_BMP)
	file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/installer/header.bmp" NSIS_HEADER_BMP)
	set(CPACK_NSIS_MUI_WELCOMEFINISHPAGE_BITMAP "${NSIS_WELCOME_BMP}")
	set(CPACK_NSIS_MUI_UNWELCOMEFINISHPAGE_BITMAP "${NSIS_WELCOME_BMP}")
	set(CPACK_NSIS_MUI_HEADERIMAGE "${NSIS_HEADER_BMP}")

	# GPLv3
	configure_file(LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt" @ONLY NEWLINE_STYLE CRLF)
	set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt")
	install(FILES "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt" DESTINATION .)

	include(CPack)
endif()
