include(GoogleTest)

set(PLAYER_ROOT "../../../..")
set(EXEC_NAME ContentSecurityManagerTests)

include_directories(
	${PLAYER_ROOT}
	${PLAYER_ROOT}/externals/contentsecuritymanager
	${PLAYER_ROOT}/externals/contentsecuritymanager/IFirebolt
	${PLAYER_ROOT}/playerLogManager
	${PLAYER_ROOT}/baseConversion
	${PLAYER_ROOT}/playerJsonObject
	${GLIB_INCLUDE_DIRS}
	${GTEST_INCLUDE_DIRS}
)

add_executable(${EXEC_NAME}
	ContentSecurityManagerHashTests.cpp
	${PLAYER_ROOT}/externals/contentsecuritymanager/ContentSecurityManager.cpp
	${PLAYER_ROOT}/externals/contentsecuritymanager/ContentSecurityManagerSession.cpp
	${PLAYER_ROOT}/externals/contentsecuritymanager/PlayerMemoryUtils.cpp
	${PLAYER_ROOT}/PlayerScheduler.cpp
	${PLAYER_ROOT}/playerLogManager/PlayerLogManager.cpp
	${PLAYER_ROOT}/baseConversion/_base64.cpp
)

target_link_libraries(${EXEC_NAME}
	${GLIB_LINK_LIBRARIES}
	${GTEST_LINK_LIBRARIES}
	${OS_LD_FLAGS}
	-pthread
)

player_utest_run_add(${EXEC_NAME})
