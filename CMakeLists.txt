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
	src/gamepad.cpp
	src/logs.cpp
	src/main.cpp
	src/mainwindow.cpp
	src/sgdb.cpp
	${RUNNER_SOURCES}
)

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
