#ifndef SHAY_AST_HPP
#define SHAY_AST_HPP
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
namespace shay {
enum class StatementKind { UseEntry, EntrySyntaxMetadata, ImportLibrary, ImportTask, Declare, InputVariable, OutputText, OutputTextExit, MarkFailure, OutputValue, ListAppend, ListSet, ListRemove, MapSet, MapRemove, SetAdd, SetRemove, SetContains, ThrowError, TryCatch, FileRead, FileWrite, FileAppend, FileExists, FileDelete, DirectoryCreate, DirectoryExists, ProcessRun, RegistryExec, RegistryCheck, PythonBlock, ReturnValue, DeclareFunction, DeclareClass, DeclareMethod, DoFunction, ExecuteClass, OutputCall, If, ForLoop, LogFileExtension, LogFileName, LogText, Timeo, Invalid };
struct Statement {
    StatementKind kind = StatementKind::Invalid;
    std::size_t line = 1;
    std::string name, value, condition, update, type_annotation, error_category, path, python_code;
    std::vector<std::string> parameters, arguments, output_names;
    std::vector<Statement> body, else_body;
    bool has_return = false;
    bool is_empty = false;
    bool entry_syntax_declaration = false;
    bool is_input_exec_definition = false;
    bool is_app_launch = false;
    std::vector<std::string> hex_values;
    bool dynamic_value = false;
    bool external_import = false;
    bool list_value = false;
    bool map_value = false;
    bool set_value = false;
    bool output_keyed = false;
    std::string output_key;
    bool output_indexed = false;
    std::size_t list_index = 0;
    std::vector<std::string> list_items;
    std::vector<std::pair<std::string,std::string>> map_items;
    std::vector<std::pair<std::string,std::string>> embedded_resources;
};
struct ParseError { std::size_t line; std::size_t column; std::string message; };
struct Program { std::vector<Statement> statements; std::vector<ParseError> errors; };
}
#endif
