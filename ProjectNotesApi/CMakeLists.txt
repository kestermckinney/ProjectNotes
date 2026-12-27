# The local API other programs on this computer use, for example an MCP server.
# See docs/ApiDesign.md.
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Network Sql)

add_library(ProjectNotesApi STATIC
    ApiCatalog.cpp      ApiCatalog.h
    ApiEndpoint.cpp     ApiEndpoint.h
    ApiRichText.cpp     ApiRichText.h
    ApiServer.cpp       ApiServer.h
    ApiService.cpp      ApiService.h
    ApiTypes.h
)
set_target_properties(ProjectNotesApi PROPERTIES AUTOMOC ON)
target_include_directories(ProjectNotesApi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ProjectNotesApi PUBLIC
    ProjectNotesCore
    ProjectNotesPlugins
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::Sql
)
