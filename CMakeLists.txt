cmake_minimum_required(VERSION 3.25)
project(MoA VERSION 0.2.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The build of this repository tests itself with the sanitizers. A host that adds this folder gets
# the libraries alone, with its own flags.
option(MOA_CHECKED "Build with all warnings and the sanitizers" ${PROJECT_IS_TOP_LEVEL})
if(MOA_CHECKED)
  add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes -Werror
                      -fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

# What the compiler and the runtime share: the host table, the types and the module.
add_library(moa_contract STATIC
  contract/arena.c contract/json.c contract/layout.c contract/module.c contract/numbers.c
  contract/table.c contract/text.c contract/types.c contract/verify.c)
target_include_directories(moa_contract PUBLIC contract)
# A multiply and an add that are fused round once and give other bits.
target_compile_options(moa_contract PUBLIC -ffp-contract=off)
if(NOT MSVC)
  target_link_libraries(moa_contract PUBLIC m)
endif()

# What a game links.
add_library(moa_runtime STATIC
  runtime/digest.c runtime/machine.c runtime/reload.c runtime/runtime.c runtime/values.c)
target_include_directories(moa_runtime PUBLIC runtime/include)
target_link_libraries(moa_runtime PRIVATE moa_contract)

add_library(moa_compiler STATIC
  compiler/assigned.c compiler/check.c compiler/check_body.c compiler/check_expr.c compiler/compile.c
  compiler/constant.c compiler/emit.c compiler/helpers.c compiler/lexer.c compiler/parser.c compiler/write.c)
target_include_directories(moa_compiler PUBLIC compiler)
target_link_libraries(moa_compiler PUBLIC moa_contract)
add_executable(moa compiler/main.c)
target_link_libraries(moa PRIVATE moa_compiler)

# A game builds the compiler when something asks for it. The command needs POSIX.
if(NOT PROJECT_IS_TOP_LEVEL)
  set_target_properties(moa moa_compiler PROPERTIES EXCLUDE_FROM_ALL ON)
  return()
endif()

add_library(moa_grammar_core STATIC tools/grammar/ebnf.c tools/grammar/grammar.c tools/grammar/lexer.c)
target_include_directories(moa_grammar_core PUBLIC tools/grammar)
target_link_libraries(moa_grammar_core PUBLIC moa_contract)
add_executable(moa_grammar tools/grammar/main.c)
target_link_libraries(moa_grammar PRIVATE moa_grammar_core)
add_executable(grammar_test tests/grammar_test.c)
target_link_libraries(grammar_test PRIVATE moa_grammar_core)

add_executable(case_test tests/case_test.c)
target_link_libraries(case_test PRIVATE moa_compiler moa_runtime)
add_executable(compiler_test tests/compiler_test.c)
target_link_libraries(compiler_test PRIVATE moa_compiler)
add_executable(runtime_test tests/runtime_test.c)
target_link_libraries(runtime_test PRIVATE moa_compiler moa_runtime)
add_executable(reload_test tests/reload_test.c)
target_link_libraries(reload_test PRIVATE moa_compiler moa_runtime)
add_executable(level_test tests/level_test.c)
target_link_libraries(level_test PRIVATE moa_runtime)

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

# The modules of the sample scripts, made by the moa command as a game build makes them.
file(GLOB MOA_SAMPLES CONFIGURE_DEPENDS prototypes/*.moa prototypes/*.json)
set(MOA_MODULES ${PROJECT_BINARY_DIR}/prototypes)
add_custom_command(
  OUTPUT ${MOA_MODULES}/weapon.wasm
  COMMAND moa build ${PROJECT_SOURCE_DIR}/prototypes --out ${MOA_MODULES}
  DEPENDS moa ${MOA_SAMPLES}
  VERBATIM)
add_custom_target(modules ALL DEPENDS ${MOA_MODULES}/weapon.wasm)

enable_testing()
add_test(NAME grammar COMMAND grammar_test ${MOA_PAGE})
add_test(NAME compiler COMMAND compiler_test)
add_test(NAME runtime COMMAND runtime_test)
add_test(NAME reload COMMAND reload_test)
add_test(NAME cases COMMAND case_test ${PROJECT_SOURCE_DIR}/prototypes ${PROJECT_SOURCE_DIR}/tests/conformance)
# The runtime alone, without a compiler, as a released game links it.
add_test(NAME level COMMAND level_test ${PROJECT_SOURCE_DIR}/prototypes/moa.capabilities.json ${MOA_MODULES})
