cmake_minimum_required(VERSION 3.25)
project(MoA VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# These programs run on the build machine alone, so each build has the sanitizers.
add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes -Werror
                    -fsanitize=address,undefined -fno-sanitize-recover=all)
add_link_options(-fsanitize=address,undefined)

add_library(moa_grammar_core STATIC tools/grammar/arena.c tools/grammar/ebnf.c
                                    tools/grammar/grammar.c tools/grammar/lexer.c)
target_include_directories(moa_grammar_core PUBLIC tools/grammar)
add_executable(moa_grammar tools/grammar/main.c)
target_link_libraries(moa_grammar PRIVATE moa_grammar_core)
add_executable(grammar_test tests/grammar_test.c)
target_link_libraries(grammar_test PRIVATE moa_grammar_core)

set(MOA_PAGE ${PROJECT_SOURCE_DIR}/docs/specification/MoaGrammar.md)
set(MOA_VSCODE ${PROJECT_BINARY_DIR}/vscode)

# The Visual Studio Code extension as an unpacked folder.
file(GLOB_RECURSE MOA_VSCODE_INPUTS CONFIGURE_DEPENDS editors/vscode/* schemas/*)
add_custom_command(
  OUTPUT ${MOA_VSCODE}/package.json
  COMMAND ${PROJECT_SOURCE_DIR}/tools/bundle.sh $<TARGET_FILE:moa_grammar> ${MOA_VSCODE}
  DEPENDS moa_grammar tools/bundle.sh tools/textmate.jq ${MOA_PAGE} ${MOA_VSCODE_INPUTS}
  VERBATIM)
add_custom_target(vscode ALL DEPENDS ${MOA_VSCODE}/package.json)

enable_testing()
add_test(NAME grammar COMMAND grammar_test ${MOA_PAGE})
