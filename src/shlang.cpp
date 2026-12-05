#include "ast.hpp"
#include "expression.hpp"
#include "imports.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "shui_source.hpp"
#include "shui_runtime_codegen.hpp"
#include "shaye.hpp"
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif
#include <iostream>
#include <iterator>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace fs=std::filesystem;
namespace {
constexpr char StringMarker='\x01';
struct Diagnostic{fs::path file;std::size_t line;std::string message;std::string source_line;std::size_t column=1;std::size_t length=1;bool warning=false;};
struct BuildContext{
 std::unordered_set<std::string>loaded,active,variables;
 std::vector<std::pair<fs::path,shay::Statement>>variable_declarations;
 std::unordered_map<std::string,shay::Statement>functions;
 std::unordered_map<std::string,std::vector<std::string>>classes;
 std::vector<std::pair<fs::path,shay::Statement>>pending_function_validation;
 std::vector<Diagnostic>diagnostics;
 std::unordered_map<std::string,std::vector<std::string>>source_lines;
 std::vector<shay::Statement>statements;
 std::vector<std::pair<std::string,std::string>>pyinit_resources;
 bool has_python_blocks=false;
 bool pyinit_preprocessing_failed=false;
 fs::path pyinit_first_file;
 std::size_t pyinit_first_line=1;
 std::string log_file_name="shay";
 std::string log_file_extension=".log";
 bool log_file_name_set=false;
 bool log_file_extension_set=false;
};
void diagnose(BuildContext&ctx,const fs::path&file,std::size_t line,const std::string&message,bool warning=false,std::size_t column=0){
 Diagnostic diagnostic;diagnostic.file=file;diagnostic.line=line;diagnostic.message=message;diagnostic.warning=warning;
 auto source=ctx.source_lines.find(file.string());
 if(source!=ctx.source_lines.end()&&line>0&&line<=source->second.size()){
  diagnostic.source_line=source->second[line-1];
  if(column)diagnostic.column=column;
  else{
   const auto first=message.find('\'');
   if(first!=std::string::npos){
    const auto last=message.find('\'',first+1);
    if(last!=std::string::npos&&last>first+1){
     const std::string target=message.substr(first+1,last-first-1);
     const auto at=diagnostic.source_line.find(target);
     if(at!=std::string::npos){diagnostic.column=at+1;diagnostic.length=target.size();}
    }
   }
   if(diagnostic.column==1){
    const auto firstCode=diagnostic.source_line.find_first_not_of(" \t\r");
    if(firstCode!=std::string::npos)diagnostic.column=firstCode+1;
   }
  }
 }
 ctx.diagnostics.push_back(std::move(diagnostic));
}
std::unordered_set<std::string> expression_names(const std::string&source){
 std::unordered_set<std::string> names;const std::regex identifier(R"([A-Za-z_][A-Za-z0-9_]*)");
 std::string unquoted;bool in_string=false,escaped=false;
 for(char ch:source){if(in_string){if(escaped)escaped=false;else if(ch=='\\')escaped=true;else if(ch=='"')in_string=false;continue;}if(ch=='"'){in_string=true;continue;}unquoted.push_back(ch);}
 for(std::sregex_iterator it(unquoted.begin(),unquoted.end(),identifier),end;it!=end;++it)names.insert(it->str());
 return names;
}

void collect_expression_uses(const std::string&source,const BuildContext&ctx,const std::unordered_set<std::string>&locals,std::unordered_set<std::string>&used){
 for(const auto&name:expression_names(source))if(ctx.variables.count(name)&&!locals.count(name))used.insert(name);
}
void collect_statement_uses(const shay::Statement&s,const BuildContext&ctx,const std::unordered_set<std::string>&locals,std::unordered_set<std::string>&used){
 switch(s.kind){
  case shay::StatementKind::OutputValue:
   for(const auto&name:s.output_names)
    if(ctx.variables.count(name)&&!locals.count(name))used.insert(name);
   break;
  case shay::StatementKind::OutputCall:
   for(const auto&arg:s.arguments)collect_expression_uses(arg,ctx,locals,used);
   break;
  case shay::StatementKind::TryCatch:{
   for(const auto&nested:s.body)collect_statement_uses(nested,ctx,locals,used);
   auto catchLocals=locals;catchLocals.insert(s.name);
   for(const auto&nested:s.else_body)collect_statement_uses(nested,ctx,catchLocals,used);
   break;
  }
     case shay::StatementKind::MapSet:
  case shay::StatementKind::MapRemove:
  case shay::StatementKind::SetAdd:
  case shay::StatementKind::SetRemove:
  case shay::StatementKind::SetContains:
   if(ctx.variables.count(s.name)&&!locals.count(s.name))used.insert(s.name);
   break;
  case shay::StatementKind::ReturnValue:
  case shay::StatementKind::Osec:
   collect_expression_uses(s.value,ctx,locals,used);
   break;
  case shay::StatementKind::ForLoop:{
   auto loopLocals=locals;loopLocals.insert(s.name);
   collect_expression_uses(s.value,ctx,loopLocals,used);
   collect_expression_uses(s.condition,ctx,loopLocals,used);
   collect_expression_uses(s.update.substr(s.name.size()+1),ctx,loopLocals,used);
   for(const auto&child:s.body)collect_statement_uses(child,ctx,loopLocals,used);
   break;
  }
  case shay::StatementKind::If:
   collect_expression_uses(s.condition,ctx,locals,used);
   for(const auto&child:s.body)collect_statement_uses(child,ctx,locals,used);
   for(const auto&child:s.else_body)collect_statement_uses(child,ctx,locals,used);
   break;
  case shay::StatementKind::LogFileExtension:
  case shay::StatementKind::LogFileName:
   if(s.dynamic_value&&ctx.variables.count(s.name)&&!locals.count(s.name))used.insert(s.name);
   break;
  case shay::StatementKind::DeclareFunction:{
   std::unordered_set<std::string>function_locals(s.parameters.begin(),s.parameters.end());
   if(s.has_return)collect_expression_uses(s.value,ctx,function_locals,used);
   for(const auto&child:s.body)collect_statement_uses(child,ctx,function_locals,used);
   break;
  }
  default:break;
 }
}
void warn_about_unused_variables(BuildContext&ctx){
 std::unordered_set<std::string>used;
 const std::unordered_set<std::string>no_locals;
 for(const auto&s:ctx.statements)collect_statement_uses(s,ctx,no_locals,used);
 for(const auto&declaration:ctx.variable_declarations)
  if(!used.count(declaration.second.name))
   diagnose(ctx,declaration.first,declaration.second.line,"variable '"+declaration.second.name+"' is never used",true);
}
struct ObjectVariableDependencies {
 std::unordered_set<std::string> required;
 std::unordered_set<std::string> provided;
};
void record_object_reads(const std::string&source,const BuildContext&ctx,const std::unordered_set<std::string>&written,ObjectVariableDependencies&dependencies){
 for(const auto&name:expression_names(source))
  if(ctx.variables.count(name)&&!written.count(name))dependencies.required.insert(name);
 static const std::regex interpolation(R"(\+_([A-Za-z_][A-Za-z0-9_]*)_\+)");
 for(std::sregex_iterator it(source.begin(),source.end(),interpolation),end;it!=end;++it){
  const std::string name=(*it)[1].str();
  if(ctx.variables.count(name)&&!written.count(name))dependencies.required.insert(name);
 }
}
void record_object_write(const std::string&name,std::unordered_set<std::string>&written){
 written.insert(name);
}
void analyze_object_function(const std::string&name,const BuildContext&ctx,std::unordered_set<std::string>&written,ObjectVariableDependencies&dependencies,std::unordered_set<std::string>&active_functions);
void analyze_object_class(const std::string&name,const BuildContext&ctx,std::unordered_set<std::string>&written,ObjectVariableDependencies&dependencies,std::unordered_set<std::string>&active_functions,std::unordered_set<std::string>&active_classes){
 if(!active_classes.insert(name).second)return;
 auto found=ctx.classes.find(name);
 if(found!=ctx.classes.end())for(const auto&method:found->second)
  analyze_object_function(method,ctx,written,dependencies,active_functions);
 active_classes.erase(name);
}
void analyze_object_statements(const std::vector<shay::Statement>&statements,const BuildContext&ctx,std::unordered_set<std::string>&written,ObjectVariableDependencies&dependencies,std::unordered_set<std::string>&active_functions,std::unordered_set<std::string>&active_classes){
 for(const auto&s:statements){
  if(s.kind!=shay::StatementKind::DeclareFunction&&s.kind!=shay::StatementKind::DeclareClass){
   record_object_reads(s.value,ctx,written,dependencies);
   record_object_reads(s.condition,ctx,written,dependencies);
   record_object_reads(s.path,ctx,written,dependencies);
  }
  switch(s.kind){
   case shay::StatementKind::Declare:
    record_object_reads(s.value,ctx,written,dependencies);
    record_object_write(s.name,written);
    break;
   case shay::StatementKind::InputVariable:
   case shay::StatementKind::FileRead:
    record_object_write(s.name,written);
    break;
   case shay::StatementKind::OutputValue:
    for(const auto&name:s.output_names)
     if(ctx.variables.count(name)&&!written.count(name))dependencies.required.insert(name);
    break;
   case shay::StatementKind::OutputCall:
    for(const auto&argument:s.arguments)record_object_reads(argument,ctx,written,dependencies);
    analyze_object_function(s.name,ctx,written,dependencies,active_functions);
    break;
   case shay::StatementKind::DoFunction:
    analyze_object_function(s.name,ctx,written,dependencies,active_functions);
    break;
   case shay::StatementKind::ExecuteClass:
    analyze_object_class(s.name,ctx,written,dependencies,active_functions,active_classes);
    break;
   case shay::StatementKind::If:{
    record_object_reads(s.condition,ctx,written,dependencies);
    auto then_written=written,else_written=written;
    analyze_object_statements(s.body,ctx,then_written,dependencies,active_functions,active_classes);
    analyze_object_statements(s.else_body,ctx,else_written,dependencies,active_functions,active_classes);
    std::unordered_set<std::string>guaranteed;
    for(const auto&name:then_written)if(else_written.count(name))guaranteed.insert(name);
    written=std::move(guaranteed);
    break;
   }
   case shay::StatementKind::ForLoop:{
    record_object_reads(s.value,ctx,written,dependencies);
    record_object_reads(s.condition,ctx,written,dependencies);
    if(s.update.size()>s.name.size()+1)record_object_reads(s.update.substr(s.name.size()+1),ctx,written,dependencies);
    auto loop_written=written;
    analyze_object_statements(s.body,ctx,loop_written,dependencies,active_functions,active_classes);
    break;
   }
   case shay::StatementKind::TryCatch:{
    auto try_written=written,catch_written=written;
    analyze_object_statements(s.body,ctx,try_written,dependencies,active_functions,active_classes);
    analyze_object_statements(s.else_body,ctx,catch_written,dependencies,active_functions,active_classes);
    std::unordered_set<std::string>guaranteed;
    for(const auto&name:try_written)if(catch_written.count(name))guaranteed.insert(name);
    written=std::move(guaranteed);
    break;
   }
   case shay::StatementKind::ReturnValue:
   case shay::StatementKind::Osec:
    record_object_reads(s.value,ctx,written,dependencies);
    break;
   case shay::StatementKind::LogFileExtension:
   case shay::StatementKind::LogFileName:
    if(s.dynamic_value)record_object_reads(s.name,ctx,written,dependencies);
    break;
   case shay::StatementKind::ListAppend:
   case shay::StatementKind::ListSet:
   case shay::StatementKind::ListRemove:
   case shay::StatementKind::MapSet:
   case shay::StatementKind::MapRemove:
   case shay::StatementKind::SetAdd:
   case shay::StatementKind::SetRemove:
    if(ctx.variables.count(s.name)&&!written.count(s.name))dependencies.required.insert(s.name);
    record_object_reads(s.value,ctx,written,dependencies);
    record_object_write(s.name,written);
    break;
   case shay::StatementKind::SetContains:
    if(ctx.variables.count(s.name)&&!written.count(s.name))dependencies.required.insert(s.name);
    record_object_reads(s.value,ctx,written,dependencies);
    break;
   case shay::StatementKind::DeclareFunction:
   case shay::StatementKind::DeclareClass:
    break;
   default:
    break;
  }
 }
}
void analyze_object_function(const std::string&name,const BuildContext&ctx,std::unordered_set<std::string>&written,ObjectVariableDependencies&dependencies,std::unordered_set<std::string>&active_functions){
 if(!active_functions.insert(name).second)return;
 auto found=ctx.functions.find(name);
 if(found!=ctx.functions.end()){
  auto function_written=written;
  const std::unordered_set<std::string>parameters(found->second.parameters.begin(),found->second.parameters.end());
  function_written.insert(parameters.begin(),parameters.end());
  if(found->second.has_return)record_object_reads(found->second.value,ctx,function_written,dependencies);
  std::unordered_set<std::string>active_classes;
  analyze_object_statements(found->second.body,ctx,function_written,dependencies,active_functions,active_classes);
  for(const auto&name:function_written)
   if(ctx.variables.count(name)&&!parameters.count(name))written.insert(name);
 }
 active_functions.erase(name);
}
ObjectVariableDependencies collect_object_dependencies(const BuildContext&ctx){
 ObjectVariableDependencies dependencies;
 std::unordered_set<std::string>written,active_functions,active_classes;
 analyze_object_statements(ctx.statements,ctx,written,dependencies,active_functions,active_classes);
 dependencies.provided=std::move(written);
 return dependencies;
}
fs::path object_dependency_path(const fs::path&object){
 fs::path path=object;path+=".shaydeps";return path;
}
bool write_object_dependencies(const fs::path&object,const ObjectVariableDependencies&dependencies){
 std::ofstream out(object_dependency_path(object),std::ios::binary|std::ios::trunc);
 if(!out)return false;
 out<<"SHAYOBJDEP1\n";
 for(const auto&name:dependencies.required)out<<"R "<<name<<"\n";
 for(const auto&name:dependencies.provided)out<<"W "<<name<<"\n";
 return static_cast<bool>(out);
}
bool read_object_dependencies(const fs::path&object,ObjectVariableDependencies&dependencies){
 std::ifstream in(object_dependency_path(object),std::ios::binary);
 if(!in)return false;
 std::string header;if(!std::getline(in,header)||header!="SHAYOBJDEP1")return false;
 char kind=0;std::string name;
 while(in>>kind>>name){
  if(kind=='R')dependencies.required.insert(name);
  else if(kind=='W')dependencies.provided.insert(name);
  else return false;
 }
 return in.eof();
}
bool validate_object_order(const std::vector<fs::path>&inputs){
 std::vector<ObjectVariableDependencies>dependencies(inputs.size());
 std::size_t metadata_count=0;
 for(std::size_t i=0;i<inputs.size();++i)
  if(read_object_dependencies(inputs[i],dependencies[i]))++metadata_count;
 if(metadata_count!=inputs.size()){
  std::cerr<<"shlang: warning: cannot fully check .sho order because dependency metadata is missing; rebuild all objects with this shlang version\n";
  return true;
 }
 bool valid=true;
 for(std::size_t i=0;i<inputs.size();++i){
  for(const auto&name:dependencies[i].required){
   bool provided_earlier=false;
   for(std::size_t j=0;j<i;++j)
    if(dependencies[j].provided.count(name)){provided_earlier=true;break;}
   if(provided_earlier)continue;
   for(std::size_t j=i+1;j<inputs.size();++j){
    if(!dependencies[j].provided.count(name))continue;
    std::cerr<<"shlang: .sho order error: '"<<inputs[i].string()<<"' reads shared variable '"<<name
             <<"' before '"<<inputs[j].string()<<"' provides it\n"
             <<"shlang: place '"<<inputs[j].filename().string()<<"' before '"<<inputs[i].filename().string()<<"' in the link command\n";
    valid=false;
    break;
   }
  }
 }
 return valid;
}

void validate_expression_names(BuildContext&ctx,const fs::path&file,std::size_t line,const std::string&source,const std::unordered_set<std::string>&locals,const std::string&label){
 for(const auto&name:expression_names(source))if(!ctx.variables.count(name)&&!locals.count(name)&&name!="true"&&name!="false"&&name!="andit"&&name!="orit"&&name!="notit")
  diagnose(ctx,file,line,label+" references unknown variable '"+name+"'");
}
void validate_condition_names(BuildContext&ctx,const fs::path&file,std::size_t line,const std::string&source,const std::unordered_set<std::string>&locals,const std::string&label){
 auto trim=[](const std::string&value){const auto first=value.find_first_not_of(" \t\r\n");if(first==std::string::npos)return std::string();const auto last=value.find_last_not_of(" \t\r\n");return value.substr(first,last-first+1);};
 const std::string condition=trim(source);
 if(condition.rfind("!#",0)==0){
  const std::string name=trim(condition.substr(2));
  if(name.empty())diagnose(ctx,file,line,"expected a function name after '!#'");
  else if(!ctx.functions.count(name))diagnose(ctx,file,line,"error condition references unknown function '"+name+"'");
  return;
 }
 validate_expression_names(ctx,file,line,condition,locals,label);
}
void collect_method_input_variables(const std::vector<shay::Statement>&body,std::unordered_set<std::string>&names){
 for(const auto&s:body){
  if(s.kind==shay::StatementKind::InputVariable)names.insert(s.name);
  collect_method_input_variables(s.body,names);
  collect_method_input_variables(s.else_body,names);
 }
}
void validate_body(BuildContext&ctx,const fs::path&file,const std::vector<shay::Statement>&body,std::unordered_set<std::string> locals,const std::string&bodyLabel,const std::string&function_name=""){
 for(const auto&s:body){
  if(s.kind==shay::StatementKind::Declare&&(s.type_annotation=="integer"||s.type_annotation=="decimal")){
    validate_expression_names(ctx,file,s.line,s.value,locals,"numeric initializer");
    locals.insert(s.name);
   }else if(s.kind==shay::StatementKind::ForLoop){
    if(s.is_app_launch){
     if(!s.error_category.empty()){}else validate_condition_names(ctx,file,s.line,s.condition,locals,"dothis condition");
     if(!ctx.functions.count(s.name))diagnose(ctx,file,s.line,"unknown inpexecdef callback '"+s.name+"'");
     else if(!ctx.functions[s.name].parameters.empty())diagnose(ctx,file,s.line,"doexec callbacks must be declared without parameters");
     validate_body(ctx,file,s.body,locals,bodyLabel,function_name);
    }else{
     auto loopLocals=locals;loopLocals.insert(s.name);
     validate_expression_names(ctx,file,s.line,s.value,loopLocals,"forlp initialization");
     validate_condition_names(ctx,file,s.line,s.condition,loopLocals,"forlp condition");
     validate_expression_names(ctx,file,s.line,s.update.substr(s.name.size()+1),loopLocals,"forlp update");
     validate_body(ctx,file,s.body,loopLocals,bodyLabel,function_name);
    }
   }else if(s.kind==shay::StatementKind::If){
   validate_condition_names(ctx,file,s.line,s.condition,locals,"ifit condition");
   validate_body(ctx,file,s.body,locals,bodyLabel,function_name);
   validate_body(ctx,file,s.else_body,locals,bodyLabel,function_name);
  }else if(s.kind==shay::StatementKind::MarkFailure){
   if(function_name.empty())diagnose(ctx,file,s.line,"!#"+s.name+" is only valid inside a function");
   else if(s.name!=function_name)diagnose(ctx,file,s.line,"!#"+s.name+" can only mark the currently executing function '"+function_name+"'");
  }else if(s.kind==shay::StatementKind::InputVariable){
   locals.insert(s.name);
  }else if(s.kind==shay::StatementKind::OutputValue){
   for(const auto&name:s.output_names)
    if(!ctx.variables.count(name)&&!locals.count(name))
     diagnose(ctx,file,s.line,"unknown variable '"+name+"' inside "+bodyLabel);
  }else if(s.kind==shay::StatementKind::Osec){
   validate_expression_names(ctx,file,s.line,s.value,locals,"osec duration");
  }else if(s.kind==shay::StatementKind::ReturnValue){
   if(function_name.empty())diagnose(ctx,file,s.line,"'forw' is only valid inside a function");
   else validate_expression_names(ctx,file,s.line,s.value,locals,"function return expression");
  }else if(s.kind==shay::StatementKind::OutputCall){
   auto fn=ctx.functions.find(s.name);
   if(fn==ctx.functions.end())diagnose(ctx,file,s.line,"unknown function '"+s.name+"' inside "+bodyLabel);
   else if(s.arguments.size()!=fn->second.parameters.size())
    diagnose(ctx,file,s.line,"function '"+s.name+"' expects "+std::to_string(fn->second.parameters.size())+" argument(s), got "+std::to_string(s.arguments.size()));
   for(const auto&arg:s.arguments)validate_expression_names(ctx,file,s.line,arg,locals,"function argument");
  }else if(s.kind==shay::StatementKind::DoFunction){
   auto fn=ctx.functions.find(s.name);
   if(fn==ctx.functions.end())diagnose(ctx,file,s.line,"unknown function '"+s.name+"' inside "+bodyLabel);
   else if(!fn->second.parameters.empty())diagnose(ctx,file,s.line,"dofunc only calls functions declared without parameters");
  }else if(s.kind==shay::StatementKind::ExecuteClass){
   if(!ctx.classes.count(s.name))diagnose(ctx,file,s.line,"unknown class '"+s.name+"' inside "+bodyLabel);
  }else if(s.kind==shay::StatementKind::LogText&&(!ctx.log_file_name_set&&!ctx.log_file_extension_set)){
   diagnose(ctx,file,s.line,"'logit/>' requires '$logindxfl' or '$logindxnm' to be configured before use");
  }else if(s.kind!=shay::StatementKind::OutputText&&s.kind!=shay::StatementKind::OutputTextExit&&s.kind!=shay::StatementKind::LogText&&s.kind!=shay::StatementKind::Osec&&s.kind!=shay::StatementKind::PythonBlock&&s.kind!=shay::StatementKind::InputVariable&&s.kind!=shay::StatementKind::RegistryExec&&s.kind!=shay::StatementKind::RegistryCheck){
   diagnose(ctx,file,s.line,"unsupported statement inside function body");
  }
 }
}
bool prepare_python_blocks(const std::string&source,std::string&prepared,const fs::path&file,BuildContext&ctx);
void load_embedded_resources(std::vector<shay::Statement>&statements,const fs::path&source_file,BuildContext&ctx){
 for(auto&statement:statements){
  if(statement.kind==shay::StatementKind::If||statement.kind==shay::StatementKind::ForLoop){
   for(const auto&resource_name:shay::detail::embedded_text_paths(statement.condition)){
    fs::path resource_path(resource_name);
    if(resource_path.is_relative())resource_path=source_file.parent_path()/resource_path;
    std::ifstream resource_file(resource_path,std::ios::binary);
    if(!resource_file){diagnose(ctx,source_file,statement.line,"cannot read embedded text file '"+resource_name+"'");continue;}
    std::ostringstream contents;contents<<resource_file.rdbuf();
    statement.embedded_resources.emplace_back(resource_name,contents.str());
   }
   load_embedded_resources(statement.body,source_file,ctx);
   load_embedded_resources(statement.else_body,source_file,ctx);
  }else if(statement.kind==shay::StatementKind::DeclareFunction||statement.kind==shay::StatementKind::DeclareClass||statement.kind==shay::StatementKind::DeclareMethod){
   load_embedded_resources(statement.body,source_file,ctx);
  }
 }
}
void load_file(const fs::path&input,BuildContext&ctx){
 std::error_code ec;const fs::path canonical=fs::weakly_canonical(input,ec);const std::string key=(ec?input:canonical).string();
 if(ctx.active.count(key)){diagnose(ctx,input,1,"circular import detected");return;}if(ctx.loaded.count(key))return;
 const std::string file_extension=input.extension().string();
 std::string extension=file_extension;
 if(extension==".shaye")extension=".shaii";else if(extension==".shpak")extension=".shay";
 if(extension!=".shay"&&extension!=".shaz"&&extension!=".shaii"&&extension!=".shui"&&extension!=".shaye"&&extension!=".shpak"){diagnose(ctx,input,1,"unsupported file extension (expected .shay, .shaz, .shaii, .shui, or .shpak)");return;}
 std::string raw_source;
 if(file_extension==".shaye"||file_extension==".shpak"){
  shay::ShayeRecords records;
  if(!shay::read_shaye_records(input,records)){diagnose(ctx,input,1,"invalid binary entry package (bad magic, version, or bytecode)");return;}
  raw_source=std::move(records.source);
  if(file_extension==".shpak"&&input.stem()=="pyinit")ctx.pyinit_resources=std::move(records.resources);
 }else{
  std::ifstream stream(input,std::ios::binary);if(!stream){diagnose(ctx,input,1,"cannot open source file");return;}
  raw_source.assign(std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>());
 }
 std::string source=raw_source;
 shay::discover_shaye_entries(input);
 {
  std::istringstream lines(raw_source);std::string text;
  auto&stored=ctx.source_lines[input.string()];
  while(std::getline(lines,text))stored.push_back(text);
 }
 if(!prepare_python_blocks(raw_source,source,input,ctx))return;
 if(extension==".shui"){
  std::vector<shay::ui::language::SourceDiagnostic> ui_diagnostics;
  if(!shay::ui::language::prepare_shui_source(input,raw_source,source,ui_diagnostics)){
   for(const auto&item:ui_diagnostics)diagnose(ctx,input,item.line,item.message);
   return;
  }
 }
 shay::Lexer lexer(source);const auto tokens=lexer.scan();shay::Parser parser(tokens);shay::Program program=parser.parse();
 load_embedded_resources(program.statements,input,ctx);
 for(const auto&e:lexer.errors())diagnose(ctx,input,e.line,e.message,false,e.column);
 for(const auto&e:program.errors)diagnose(ctx,input,e.line,e.message,false,e.column);
 ctx.active.insert(key);
 for(const auto&s:program.statements){
  if(s.kind==shay::StatementKind::EntrySyntaxMetadata)continue;
  if(s.kind==shay::StatementKind::UseEntry){
   const auto entries=shay::discover_shaye_entries(input);
   const auto entry=entries.find(s.name);
   if(entry!=entries.end())load_file(entry->second,ctx);
   continue;
  }
  if(s.kind==shay::StatementKind::ImportLibrary||s.kind==shay::StatementKind::ImportTask){
   const bool library=s.kind==shay::StatementKind::ImportLibrary;const std::string required=library?".shaii":".shaz";
   if(extension==".shaii"&&library){diagnose(ctx,input,s.line,".shaii files cannot import other .shaii libraries");continue;}
   if(fs::path(s.value).extension()!=required){diagnose(ctx,input,s.line,std::string("$")+(library?"shaiiport":"shazport")+" requires a "+required+" file");continue;}
   load_file(shay::resolve_import(input,s.value,library&&!s.external_import),ctx);continue;
  }
  if(s.kind==shay::StatementKind::LogFileExtension){if(!s.dynamic_value)ctx.log_file_extension=s.value;ctx.log_file_extension_set=true;ctx.statements.push_back(s);continue;}
  if(s.kind==shay::StatementKind::LogFileName){if(!s.dynamic_value)ctx.log_file_name=s.value;ctx.log_file_name_set=true;ctx.statements.push_back(s);continue;}
  if(s.kind==shay::StatementKind::Declare){
   if(extension==".shaz"){diagnose(ctx,input,s.line,"Zeccurs files are variable-free; variable declarations are not allowed");continue;}
   if(!ctx.variables.insert(s.name).second){diagnose(ctx,input,s.line,"variable '"+s.name+"' is already declared");continue;}
   ctx.variable_declarations.emplace_back(input,s);
  }else if(s.kind==shay::StatementKind::InputVariable){
   if(extension==".shaz"){diagnose(ctx,input,s.line,"Zeccurs files are variable-free; 'inpvarforw' is not allowed");continue;}
   // First use declares the variable; later uses intentionally reuse it.
   if(ctx.variables.insert(s.name).second)ctx.variable_declarations.emplace_back(input,s);
  }else if(s.kind==shay::StatementKind::FileRead){
   if(extension==".shaz"){diagnose(ctx,input,s.line,"Zeccurs files are variable-free; 'fileread' is not allowed");continue;}
   if(ctx.variables.insert(s.name).second)ctx.variable_declarations.emplace_back(input,s);
  }else if(s.kind==shay::StatementKind::DeclareFunction){
   if(extension!=".shaii"&&file_extension!=".shpak"&&!s.entry_syntax_declaration&&!s.is_input_exec_definition){diagnose(ctx,input,s.line,"'$declr' is only allowed in .shaii files; entry-defined function syntax requires its $useentry");continue;}
   if(ctx.functions.count(s.name)){diagnose(ctx,input,s.line,"function '"+s.name+"' is already declared");continue;}
   ctx.functions.emplace(s.name,s);
   ctx.pending_function_validation.emplace_back(input,s);
  }else if(s.kind==shay::StatementKind::DeclareClass){
   if(extension!=".shaii"&&extension!=".shui"&&file_extension!=".shpak"){diagnose(ctx,input,s.line,"class declarations are only allowed in .shaii or .shui files");continue;}
   if(ctx.classes.count(s.name)){diagnose(ctx,input,s.line,"class '"+s.name+"' is already declared");continue;}
   std::vector<std::string> methods;bool valid=true;
   for(const auto&method:s.body)
    if(ctx.functions.count(method.name)){diagnose(ctx,input,method.line,"method or function '"+method.name+"' is already declared");valid=false;}
   if(valid){
    // Method input variables are stored in the shared Shay variable table.
    // Register them during compilation so code after $doclass can reference them.
    std::unordered_set<std::string> method_input_variables;
    for(const auto&method:s.body)collect_method_input_variables(method.body,method_input_variables);
    for(const auto&name:method_input_variables)ctx.variables.insert(name);
    for(const auto&method:s.body){
     shay::Statement function=method;function.kind=shay::StatementKind::DeclareFunction;
     ctx.functions.emplace(function.name,function);
     ctx.pending_function_validation.emplace_back(input,function);
     ctx.statements.push_back(function);
     methods.push_back(function.name);
    }
    ctx.classes.emplace(s.name,std::move(methods));
   }
  }else if(s.kind==shay::StatementKind::DoFunction){
   if(extension==".shaz")diagnose(ctx,input,s.line,"'dofunc' is not allowed in .shaz files");
   else{
    auto fn=ctx.functions.find(s.name);
    if(fn==ctx.functions.end())diagnose(ctx,input,s.line,"unknown function '"+s.name+"'");
    else if(!fn->second.parameters.empty())diagnose(ctx,input,s.line,"dofunc only calls functions declared without parameters");
   }
  }else if(s.kind==shay::StatementKind::ExecuteClass){
   if(extension==".shaz")diagnose(ctx,input,s.line,"'$doclass' is not allowed in .shaz files");
   else if(!ctx.classes.count(s.name))diagnose(ctx,input,s.line,"unknown class '"+s.name+"'");
  }else if(s.kind==shay::StatementKind::ForLoop){
   if(extension==".shaz"){diagnose(ctx,input,s.line,"Zeccurs files are variable-free; forlp is not allowed");continue;}
   if(s.is_app_launch){
    if(s.error_category.empty())validate_condition_names(ctx,input,s.line,s.condition,{},"dothis condition");
    if(!ctx.functions.count(s.name))diagnose(ctx,input,s.line,"unknown inpexecdef callback '"+s.name+"'");
    else if(!ctx.functions[s.name].parameters.empty())diagnose(ctx,input,s.line,"doexec callbacks must be declared without parameters");
    validate_body(ctx,input,s.body,{},"dothis block");
   }else{
    std::unordered_set<std::string> loop_locals{s.name};
    validate_expression_names(ctx,input,s.line,s.value,loop_locals,"forlp initialization");
    validate_condition_names(ctx,input,s.line,s.condition,loop_locals,"forlp condition");
    validate_expression_names(ctx,input,s.line,s.update.substr(s.name.size()+1),loop_locals,"forlp update");
    validate_body(ctx,input,s.body,loop_locals,"forlp block");
   }
  }else if(s.kind==shay::StatementKind::If){
   validate_condition_names(ctx,input,s.line,s.condition,{},"ifit condition");
   validate_body(ctx,input,s.body,{},"ifit block");
   validate_body(ctx,input,s.else_body,{},"elseit block");
  }else if(s.kind==shay::StatementKind::Osec){
   validate_expression_names(ctx,input,s.line,s.value,{},"osec duration");
  }else if(s.kind==shay::StatementKind::OutputValue){
   for(const auto&name:s.output_names)
    if(!ctx.variables.count(name))diagnose(ctx,input,s.line,"unknown variable '"+name+"'");
  }else if(s.kind==shay::StatementKind::OutputCall){
   auto fn=ctx.functions.find(s.name);
   if(fn==ctx.functions.end())diagnose(ctx,input,s.line,"unknown function '"+s.name+"'");
   else if(s.arguments.size()!=fn->second.parameters.size())
    diagnose(ctx,input,s.line,"function '"+s.name+"' expects "+std::to_string(fn->second.parameters.size())+" argument(s), got "+std::to_string(s.arguments.size()));
   for(const auto&arg:s.arguments)validate_expression_names(ctx,input,s.line,arg,{},"function argument");
  }else if(s.kind==shay::StatementKind::MarkFailure){
   diagnose(ctx,input,s.line,"!#"+s.name+" is only valid inside a function");
  }else if(s.kind==shay::StatementKind::ReturnValue){
   diagnose(ctx,input,s.line,"'forw' is only valid inside a function");
  }
  if(s.kind==shay::StatementKind::LogText&&(!ctx.log_file_name_set&&!ctx.log_file_extension_set))
   diagnose(ctx,input,s.line,"'logit/>' requires '$logindxfl' or '$logindxnm' to be configured before use");
  ctx.statements.push_back(s);
 }
 ctx.active.erase(key);ctx.loaded.insert(key);
}
std::string object_entry_symbol(const fs::path&object){
 std::string symbol="shay_program_entry_";
 for(unsigned char c:object.stem().string())symbol+=std::isalnum(c)?static_cast<char>(c):'_';
 return symbol;
}
std::string cpp_string(const std::string&value){
 std::ostringstream out;out<<'"';for(unsigned char c:value){switch(c){case '\\':out<<"\\\\";break;case '"':out<<"\\\"";break;case '\n':out<<"\\n";break;case '\r':out<<"\\r";break;case '\t':out<<"\\t";break;default:if(c<32||c>=127){const char octal[]="01234567";out<<"\\"<<octal[(c>>6)&7]<<octal[(c>>3)&7]<<octal[c&7];}else out<<static_cast<char>(c);}}out<<'"';return out.str();
}
std::string pyinit_hex_encode(const std::string&value){
 static constexpr char digits[]="0123456789abcdef";
 std::string encoded;encoded.reserve(value.size()*2);
 for(unsigned char byte:value){encoded.push_back(digits[byte>>4]);encoded.push_back(digits[byte&0x0f]);}
 return encoded;
}
bool prepare_python_blocks(const std::string&source,std::string&prepared,const fs::path&file,BuildContext&ctx){
 std::istringstream input(source);std::ostringstream output;std::string line;std::size_t line_number=0;
 bool pyinit_enabled=false,valid=true;
 while(std::getline(input,line)){
  ++line_number;std::string current=line;
  const auto first=current.find_first_not_of(" \t\r");
  if(first==std::string::npos)current.clear();
  else{const auto last=current.find_last_not_of(" \t\r");current=current.substr(first,last-first+1);}
  if(current=="$useentry pyinit"){pyinit_enabled=true;output<<line<<'\n';continue;}
  if(current!="$initpy"){output<<line<<'\n';continue;}
  if(!pyinit_enabled){diagnose(ctx,file,line_number,"'$initpy' requires '$useentry pyinit' before the block");valid=false;output<<line<<'\n';continue;}
  if(!ctx.has_python_blocks){ctx.pyinit_first_file=file;ctx.pyinit_first_line=line_number;}
  ctx.has_python_blocks=true;
  std::string code;std::vector<std::string>consumed;bool closed=false;
  while(std::getline(input,line)){
   ++line_number;consumed.push_back(line);std::string ending=line;
   const auto begin=ending.find_first_not_of(" \t\r");
   if(begin==std::string::npos)ending.clear();
   else{const auto end=ending.find_last_not_of(" \t\r");ending=ending.substr(begin,end-begin+1);}
   if(ending=="$endpy"){closed=true;break;}
   code+=line;code.push_back('\n');
  }
  if(!closed){diagnose(ctx,file,line_number,"expected '$endpy' to close the Python block");valid=false;break;}
  output<<"pyblock/> \""<<pyinit_hex_encode(code)<<"\"\n";
  for(std::size_t i=0;i<consumed.size();++i)output<<'\n';
 }
 prepared=output.str();if(!valid)ctx.pyinit_preprocessing_failed=true;return valid;
}
class ExpressionEmitter{
 std::string source;std::size_t at=0;
 void skip(){while(at<source.size()&&std::isspace(static_cast<unsigned char>(source[at])))++at;}
 bool take(char c){skip();if(at<source.size()&&source[at]==c){++at;return true;}return false;}
 std::string factor(){
  skip();
  if(take('+'))return "(+"+factor()+")";
  if(take('-'))return "(-"+factor()+")";
  if(take('(')){auto value=expression();if(!take(')'))throw std::runtime_error("missing ')' in generated expression");return "("+value+")";}
  skip();const std::size_t start=at;
  if(at<source.size()&&(std::isdigit(static_cast<unsigned char>(source[at]))||source[at]=='.')){
   while(at<source.size()&&(std::isdigit(static_cast<unsigned char>(source[at]))||source[at]=='.'))++at;
   return source.substr(start,at-start);
  }
  if(at<source.size()&&(std::isalpha(static_cast<unsigned char>(source[at]))||source[at]=='_')){
   while(at<source.size()&&(std::isalnum(static_cast<unsigned char>(source[at]))||source[at]=='_'))++at;
   return "shay_number(values,"+cpp_string(source.substr(start,at-start))+")";
  }
  throw std::runtime_error("invalid generated numeric expression");
 }
 std::string term(){
  std::string value=factor();
  for(;;){if(take('*'))value="("+value+" * "+factor()+")";else if(take('/'))value="shay_div("+value+", "+factor()+")";else break;}
  return value;
 }
 std::string expression(){
  std::string value=term();
  for(;;){if(take('+'))value="("+value+" + "+term()+")";else if(take('-'))value="("+value+" - "+term()+")";else break;}
  return value;
 }
public:
 explicit ExpressionEmitter(const std::string&text):source(text){}
 std::string emit(){auto result=expression();skip();if(at!=source.size())throw std::runtime_error("unexpected generated expression token");return result;}
};
std::string cpp_expression(const std::string&source){try{return ExpressionEmitter(source).emit();}catch(...){return "0";}}
std::string cpp_condition(const std::string&raw,const std::vector<std::pair<std::string,std::string>>&resources={}){
 auto trim=[](const std::string&s){
  std::size_t first=0,last=s.size();
  while(first<last&&std::isspace(static_cast<unsigned char>(s[first])))++first;
  while(last>first&&std::isspace(static_cast<unsigned char>(s[last-1])))--last;
  return s.substr(first,last-first);
 };
 std::string condition=trim(raw);
 if(condition.rfind("!#",0)==0)return "shay_failed("+cpp_string(trim(condition.substr(2)))+")";
 auto wraps=[](const std::string&s){
  if(s.size()<2||s.front()!='('||s.back()!=')')return false;
  int depth=0;
  for(std::size_t i=0;i<s.size();++i){
   if(s[i]=='(')++depth;else if(s[i]==')')--depth;
   if(depth==0&&i+1<s.size())return false;
   if(depth<0)return false;
  }
  return depth==0;
 };
 while(wraps(condition))condition=trim(condition.substr(1,condition.size()-2));
 auto split=[&](const std::string&word){
   int depth=0;bool quoted=false,escaped=false;
   for(std::size_t i=0;i+word.size()<=condition.size();++i){
    if(quoted){if(escaped)escaped=false;else if(condition[i]=='\\')escaped=true;else if(condition[i]=='"')quoted=false;continue;}
    if(condition[i]=='"'){quoted=true;continue;}
    if(condition[i]=='('){++depth;continue;}
    if(condition[i]==')'){--depth;continue;}
    if(depth==0&&condition.compare(i,word.size(),word)==0){
     const bool left=i==0||std::isspace(static_cast<unsigned char>(condition[i-1]));
     const auto end=i+word.size();
     const bool right=end==condition.size()||std::isspace(static_cast<unsigned char>(condition[end]));
     if(left&&right)return i;
    }
   }
   return std::string::npos;
  };
 auto expand_rhs=[&](const std::string&left,const std::string&right){
  const std::string rhs=trim(right);
  const std::string operators[]={ "==","!=","=",">=","<=",">","<" };
  bool starts=false;for(const auto&op:operators)if(rhs.rfind(op,0)==0){starts=true;break;}
  if(!starts)return rhs;
  for(const auto&op:operators){
   int depth=0;bool quoted=false,escaped=false;
   for(std::size_t i=0;i+op.size()<=left.size();++i){
    if(quoted){if(escaped)escaped=false;else if(left[i]=='\\')escaped=true;else if(left[i]=='"')quoted=false;continue;}
    if(left[i]=='"'){quoted=true;continue;}
    if(left[i]=='('){++depth;continue;}if(left[i]==')'){--depth;continue;}
    if(depth==0&&left.compare(i,op.size(),op)==0)return trim(left.substr(0,i))+" "+rhs;
   }
  }
  return rhs;
 };
 auto pos=split("orit");
 if(pos!=std::string::npos)return "("+cpp_condition(condition.substr(0,pos),resources)+" || "+cpp_condition(expand_rhs(condition.substr(0,pos),condition.substr(pos+4)),resources)+")";
 pos=split("andit");
 if(pos!=std::string::npos)return "("+cpp_condition(condition.substr(0,pos),resources)+" && "+cpp_condition(expand_rhs(condition.substr(0,pos),condition.substr(pos+5)),resources)+")";
 if(condition.size()>=5&&condition.compare(0,5,"notit")==0&&
    (condition.size()==5||std::isspace(static_cast<unsigned char>(condition[5]))))
  return "!("+cpp_condition(condition.substr(5),resources)+")";
 const std::string operators[]={">=","<=","==","!=",">","<","="};
 for(const auto&op:operators){
   int depth=0;bool quoted=false,escaped=false;
   for(std::size_t i=0;i+op.size()<=condition.size();++i){
    if(quoted){if(escaped)escaped=false;else if(condition[i]=='\\')escaped=true;else if(condition[i]=='"')quoted=false;continue;}
    if(condition[i]=='"'){quoted=true;continue;}
    if(condition[i]=='('){++depth;continue;}if(condition[i]==')'){--depth;continue;}
    if(depth==0&&condition.compare(i,op.size(),op)==0){
    const std::string lhs=trim(condition.substr(0,i));
    const std::string rhs=trim(condition.substr(i+op.size()));
    std::string embedded_name;
    if(shay::detail::parse_embedded_text_resource(rhs,embedded_name)){
     auto resource=std::find_if(resources.begin(),resources.end(),[&](const auto&item){return item.first==embedded_name;});
     if(resource==resources.end())return "false";
     if((op=="=="||op=="="||op=="!=")&&!lhs.empty()&&(std::isalpha(static_cast<unsigned char>(lhs[0]))||lhs[0]=='_')&&lhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")==std::string::npos)
      return std::string("(")+(op=="!="?"!":"")+"shay_embedded_contains(values.at("+cpp_string(lhs)+"),"+cpp_string(resource->second)+"))";
     return "false";
    }
    if(rhs.size()>=2&&rhs.front()=='"'&&rhs.back()=='"'){
     if((op=="=="||op=="="||op=="!=")&&!lhs.empty()&&(std::isalpha(static_cast<unsigned char>(lhs[0]))||lhs[0]=='_')&&lhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")==std::string::npos)
      return "(values.at("+cpp_string(lhs)+") "+(op=="!="?"!=":"==")+" "+rhs+")";
     return "false";
    }
    const std::string cpp_op=op=="="?"==":op;
    return "("+cpp_expression(condition.substr(0,i))+" "+cpp_op+" "+cpp_expression(condition.substr(i+op.size()))+")";
   }
  }
 }
 return cpp_expression(condition);
}
#ifndef _WIN32
std::string shell_quote(const std::string&value){
 std::string out="'";for(char c:value){if(c=='\'')out+="'\\''";else out+=c;}return out+"'";
}
#endif
void emit_body(std::ostream&out,const std::vector<shay::Statement>&body,const BuildContext&ctx,const std::string&indent,const std::string&function_name=""){
 for(const auto&s:body){
  switch(s.kind){
   case shay::StatementKind::Declare:
     if(s.type_annotation=="integer"||s.type_annotation=="decimal")
      out<<indent<<"values["<<cpp_string(s.name)<<"] = shay_format_number("<<(s.type_annotation=="integer"?"shay_require_integer("+cpp_expression(s.value)+","+cpp_string(s.name)+")":cpp_expression(s.value))<<");\n";
     break;
    case shay::StatementKind::InputVariable:
    if(!s.value.empty())out<<indent<<"shay_runtime_write("<<cpp_string(s.value)<<");\n";
    out<<indent<<"std::getline(std::cin, values["<<cpp_string(s.name)<<"]);\n";
    if(!function_name.empty()){
     bool is_class_method=false;
     for(const auto&entry:ctx.classes)
      if(std::find(entry.second.begin(),entry.second.end(),function_name)!=entry.second.end()){is_class_method=true;break;}
     if(is_class_method)out<<indent<<"global_values["<<cpp_string(s.name)<<"] = values["<<cpp_string(s.name)<<"];\n";
    }
    break;
   case shay::StatementKind::PythonBlock:
    out<<indent<<"shay_execute_python("<<cpp_string(s.python_code)<<");\n";break;
   case shay::StatementKind::MarkFailure:
    if(!function_name.empty()){
     out<<indent<<"shay_failures["<<cpp_string(function_name)<<"]="<<cpp_string("function explicitly marked as failed")<<"; shay_handled_failures.erase("<<cpp_string(function_name)<<");\n";
    }
    break;
   case shay::StatementKind::ReturnValue:
    out<<indent<<"return ("<<cpp_expression(s.value)<<");\n";break;
   case shay::StatementKind::Osec:
    out<<indent<<"{ const double shay_osec_seconds = "<<cpp_expression(s.value)<<"; if(!std::isfinite(shay_osec_seconds)||shay_osec_seconds<0) throw std::runtime_error(\"osec duration must be a finite, non-negative number\"); std::this_thread::sleep_for(std::chrono::duration<double>(shay_osec_seconds)); }\n";break;
   case shay::StatementKind::OutputText:
    out<<indent<<"shay_runtime_write((shay_interpolate("<<cpp_string(s.value)<<", values) + "<<cpp_string("\n")<<").c_str());\n";break;
   case shay::StatementKind::LogText:
    out<<indent<<"shay_log(shay_interpolate("<<cpp_string(s.value)<<", values));\n";break;
   case shay::StatementKind::OutputTextExit:
    out<<indent<<"shay_runtime_write((shay_interpolate("<<cpp_string(s.value)<<", values) + "<<cpp_string("\n")<<").c_str()); throw ShayExit{};\n";break;
   case shay::StatementKind::OutputValue:
    for(const auto&name:s.output_names){
     if(s.output_indexed)
      out<<indent<<"{ auto list=shay_lists.find("<<cpp_string(name)<<"); if(list==shay_lists.end()) throw std::runtime_error("<<cpp_string("unknown list '"+name+"'")<<"); if("<<s.list_index<<" >= list->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+name+"'")<<"); shay_runtime_write((list->second["<<s.list_index<<"] + "<<cpp_string("\n")<<").c_str()); }\n";
     else if(s.output_keyed)
      out<<indent<<"{ auto m=shay_maps.find("<<cpp_string(name)<<"); if(m==shay_maps.end()) throw std::runtime_error("<<cpp_string("unknown map '"+name+"'")<<"); auto e=std::find_if(m->second.begin(),m->second.end(),[&](const auto&v){return v.first=="<<cpp_string(s.output_key)<<";}); if(e==m->second.end()) throw std::runtime_error("<<cpp_string("unknown map key '"+s.output_key+"'")<<"); shay_runtime_write((e->second + "<<cpp_string("\n")<<").c_str()); }\n";
     else
      out<<indent<<"{ auto m=shay_maps.find("<<cpp_string(name)<<"); auto set=shay_sets.find("<<cpp_string(name)<<"); auto list=shay_lists.find("<<cpp_string(name)<<"); if(m!=shay_maps.end()) { for(const auto& e:m->second) shay_runtime_write((e.first + "<<cpp_string(" = ")<<" + e.second + "<<cpp_string("\n")<<").c_str()); } else if(set!=shay_sets.end()) { for(const auto& v:set->second) shay_runtime_write((v + "<<cpp_string("\n")<<").c_str()); } else if(list!=shay_lists.end()) { for(const auto& v:list->second) shay_runtime_write((v + "<<cpp_string("\n")<<").c_str()); } else { auto v=values.find("<<cpp_string(name)<<"); if(v==values.end()) throw std::runtime_error("<<cpp_string("unknown variable '"+name+"'")<<"); shay_runtime_write(((v->second.size()>0&&v->second[0]==2?std::string("<<cpp_string("undef")<<"):v->second) + "<<cpp_string("\n")<<").c_str()); } }\n";
    }
    break;
   case shay::StatementKind::ListAppend:
   case shay::StatementKind::ListSet:
   case shay::StatementKind::ListRemove:{
    out<<indent<<"{ auto it=shay_lists.find("<<cpp_string(s.name)<<"); if(it==shay_lists.end()) throw std::runtime_error("<<cpp_string("unknown list '"+s.name+"'")<<"); ";
    if(s.kind==shay::StatementKind::ListAppend)out<<"it->second.push_back("<<cpp_string(s.value)<<"); ";
    else if(s.kind==shay::StatementKind::ListSet)out<<"if("<<s.list_index<<" >= it->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+s.name+"'")<<"); it->second["<<s.list_index<<"]="<<cpp_string(s.value)<<"; ";
    else out<<"if("<<s.list_index<<" >= it->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+s.name+"'")<<"); it->second.erase(it->second.begin()+"<<s.list_index<<"); ";
    out<<"}\n";break;
   }
   case shay::StatementKind::MapSet:
   case shay::StatementKind::MapRemove:
   case shay::StatementKind::SetAdd:
   case shay::StatementKind::SetRemove:
   case shay::StatementKind::SetContains:{
    if(s.kind==shay::StatementKind::MapSet||s.kind==shay::StatementKind::MapRemove){
     out<<indent<<"{ auto m=shay_maps.find("<<cpp_string(s.name)<<"); if(m==shay_maps.end()) throw std::runtime_error("<<cpp_string("unknown map '"+s.name+"'")<<"); auto e=std::find_if(m->second.begin(),m->second.end(),[&](const auto&v){return v.first=="<<cpp_string(s.output_key)<<";}); ";
     if(s.kind==shay::StatementKind::MapSet)out<<"if(e==m->second.end()) m->second.push_back({"<<cpp_string(s.output_key)<<","<<cpp_string(s.value)<<"}); else e->second="<<cpp_string(s.value)<<"; ";
     else out<<"if(e==m->second.end()) throw std::runtime_error("<<cpp_string("unknown map key '"+s.output_key+"'")<<"); m->second.erase(e); ";
     out<<"}\n";
    }else{
     out<<indent<<"{ auto set=shay_sets.find("<<cpp_string(s.name)<<"); if(set==shay_sets.end()) throw std::runtime_error("<<cpp_string("unknown set '"+s.name+"'")<<"); auto item=std::find(set->second.begin(),set->second.end(),"<<cpp_string(s.value)<<"); ";
     if(s.kind==shay::StatementKind::SetAdd)out<<"if(item==set->second.end()) set->second.push_back("<<cpp_string(s.value)<<"); ";
     else if(s.kind==shay::StatementKind::SetRemove)out<<"if(item==set->second.end()) throw std::runtime_error("<<cpp_string("unknown set item '"+s.value+"'")<<"); set->second.erase(item); ";
     else out<<"shay_runtime_write(item==set->second.end()?"<<cpp_string("false\n")<<":"<<cpp_string("true\n")<<"); ";
     out<<"}\n";
    }
    break;
   }
   case shay::StatementKind::FileRead:
    out<<indent<<"{ std::ifstream shay_file("<<cpp_string(s.path)<<", std::ios::binary); if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot read file '"+s.path+"'")<<", "<<s.line<<"); std::ostringstream shay_contents; shay_contents<<shay_file.rdbuf(); values["<<cpp_string(s.name)<<"]=shay_contents.str(); }\n";break;
   case shay::StatementKind::FileWrite:
   case shay::StatementKind::FileAppend:
    out<<indent<<"{ std::ofstream shay_file("<<cpp_string(s.path)<<", std::ios::binary | "<<(s.kind==shay::StatementKind::FileAppend?"std::ios::app":"std::ios::trunc")<<"); if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot write file '"+s.path+"'")<<", "<<s.line<<"); shay_file<<"<<cpp_string(s.value)<<"; if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("failed while writing file '"+s.path+"'")<<", "<<s.line<<"); }\n";break;
   case shay::StatementKind::FileExists:
    out<<indent<<"shay_runtime_write(std::filesystem::exists("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<");\n";break;
   case shay::StatementKind::FileDelete:
    out<<indent<<"{ std::error_code ec; if(!std::filesystem::remove("<<cpp_string(s.path)<<",ec)||ec) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot delete file '"+s.path+"'")<<", "<<s.line<<"); }\n";break;
   case shay::StatementKind::DirectoryCreate:
    out<<indent<<"{ std::error_code ec; std::filesystem::create_directories("<<cpp_string(s.path)<<",ec); if(ec) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot create directory '"+s.path+"'")<<", "<<s.line<<"); shay_runtime_write(std::filesystem::is_directory("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<"); }\n";break;
   case shay::StatementKind::DirectoryExists:
    out<<indent<<"shay_runtime_write(std::filesystem::is_directory("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<");\n";break;
   case shay::StatementKind::RegistryExec:
#ifdef _WIN32
    out<<indent<<"if(shay_run_process("<<cpp_string("reg")<<", {"<<cpp_string("import")<<", "<<cpp_string(s.path)<<"})!=0) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("failed to import '"+s.path+"'")<<", "<<s.line<<");\n";
#else
    out<<indent<<"throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("Registry import is Windows-only")<<", "<<s.line<<");\n";
#endif
    break;
   case shay::StatementKind::RegistryCheck:
    out<<indent<<"if(!shay_registry_has_all_dwords({";
    for(std::size_t i=0;i<s.hex_values.size();++i){if(i)out<<", ";out<<"static_cast<std::uint32_t>("<<s.hex_values[i]<<")";}
    out<<"})) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("one or more requested DWORD values were not found")<<", "<<s.line<<");\n";
    break;
   case shay::StatementKind::ProcessRun:{
    if(s.is_app_launch){
     out<<indent<<"{ const int shay_launch_status=shay_run_process("<<cpp_string(s.path)<<", {";
     for(std::size_t i=0;i<s.arguments.size();++i){if(i)out<<", ";out<<cpp_string(s.arguments[i]);}
     out<<"}); if(shay_launch_status!=0) throw ShayError("<<cpp_string("process")<<", "<<cpp_string("application launch failed: "+s.path)<<", "<<s.line<<"); }\n";
    }else{
     out<<indent<<"shay_runtime_write((std::to_string(shay_run_process("<<cpp_string(s.path)<<", {";
     for(std::size_t i=0;i<s.arguments.size();++i){if(i)out<<", ";out<<cpp_string(s.arguments[i]);}
     out<<"})) + "<<cpp_string("\n")<<").c_str());\n";
    }
    break;
   }
   case shay::StatementKind::ThrowError:
    out<<indent<<"throw ShayError("<<cpp_string(s.error_category)<<", "<<cpp_string(s.value)<<", "<<s.line<<");\n";break;
   case shay::StatementKind::TryCatch:
    out<<indent<<"try {\n";
    emit_body(out,s.body,ctx,indent+"    ",function_name);
    out<<indent<<"} catch(const ShayError& shay_error) {\n";
    out<<indent<<"    values["<<cpp_string(s.name)<<"] = shay_error.what();\n";
    out<<indent<<"} catch(const std::exception& shay_error) {\n";
    out<<indent<<"    values["<<cpp_string(s.name)<<"] = std::string("<<cpp_string("runtime: ")<<") + shay_error.what();\n";
    out<<indent<<"}\n";
    emit_body(out,s.else_body,ctx,indent,function_name);
    break;
   case shay::StatementKind::If:
    out<<indent<<"if ("<<cpp_condition(s.condition,s.embedded_resources)<<") {\n";
    emit_body(out,s.body,ctx,indent+" ",function_name);
    out<<indent<<"}";
    if(!s.else_body.empty()){out<<" else {\n";emit_body(out,s.else_body,ctx,indent+" ",function_name);out<<indent<<"}";}
    out<<"\n";break;
      case shay::StatementKind::ForLoop:{
    if(s.is_app_launch){
     out<<indent<<"{ const int shay_launch_status=shay_run_process("<<cpp_string(s.path)<<", {}); ";
     if(!s.error_category.empty())out<<"if(shay_launch_status!=0) shay_failures["<<cpp_string(s.error_category)<<"]="<<cpp_string("application launch failed: "+s.path)<<"; else shay_failures.erase("<<cpp_string(s.error_category)<<"); ";
     out<<"if("<<cpp_condition(s.condition)<<") {\n";
     emit_body(out,s.body,ctx,indent+"  ",function_name);
     out<<indent<<"} if(shay_launch_status==0) { shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<"); try { shay_fn_"<<s.name<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; } } }\n";
     break;
    }
    std::string condition=s.condition;std::replace(condition.begin(),condition.end(),'{','<');std::replace(condition.begin(),condition.end(),'}','>');
    const std::string tail=s.update.substr(s.name.size());
    const char operation=tail.empty()?'?':tail.front();
    const std::string operand=tail.size()>1?tail.substr(1):"0";
    const std::string left="shay_number(values,"+cpp_string(s.name)+")";
    const std::string right=cpp_expression(operand);
    const std::string arithmetic=operation=='/'?"shay_div("+left+", "+right+")":left+" "+std::string(1,operation)+" ("+right+")";
    out<<indent<<"{ values["<<cpp_string(s.name)<<"] = shay_format_number("<<(s.type_annotation=="integer"?"shay_require_integer("+cpp_expression(s.value)+","+cpp_string(s.name)+")":cpp_expression(s.value))<<");\n";
    out<<indent<<" for (; "<<cpp_condition(condition)<<"; values["<<cpp_string(s.name)<<"] = shay_format_number("<<(s.type_annotation=="integer"?"shay_require_integer("+arithmetic+","+cpp_string(s.name)+")":arithmetic)<<")) {\n";
    emit_body(out,s.body,ctx,indent+"  ",function_name);
    out<<indent<<" }\n"<<indent<<"}\n";break;
   }
case shay::StatementKind::OutputCall:{
    auto fn=ctx.functions.find(s.name);
    if(fn==ctx.functions.end())break;
    out<<indent<<"shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<");\n";
    out<<indent<<"try {\n";
    if(fn->second.has_return)out<<indent<<" { auto shay_result = ";
    out<<indent<<(fn->second.has_return?"  ":" ")<<"shay_fn_"<<s.name<<"(values";
    for(const auto&arg:s.arguments)out<<", "<<cpp_expression(arg);
    out<<")";
    if(fn->second.has_return)out<<"; if(!shay_failures.count("<<cpp_string(s.name)<<")) { std::ostringstream shay_nested_call; shay_nested_call<<std::setprecision(15)<<shay_result<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_nested_call.str().c_str()); } }";
    out<<";\n";
    out<<indent<<"} catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; }\n";
    break;
   }
   case shay::StatementKind::DoFunction:{
    auto fn=ctx.functions.find(s.name);if(fn==ctx.functions.end())break;
    out<<indent<<"shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<");\n";
     if(fn->second.has_return)
      out<<indent<<"try { { std::ostringstream shay_call_output; shay_call_output<<std::setprecision(15)<<shay_fn_"<<s.name<<"(values)<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_call_output.str().c_str()); } } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; }\n";
     else
      out<<indent<<"try { shay_fn_"<<s.name<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; }\n";
    break;
   }
   case shay::StatementKind::ExecuteClass:{
    auto klass=ctx.classes.find(s.name);if(klass==ctx.classes.end())break;
    for(const auto&method:klass->second){
     out<<indent<<"shay_failures.erase("<<cpp_string(method)<<"); shay_handled_failures.erase("<<cpp_string(method)<<");\n";
      auto fn=ctx.functions.find(method);
      if(fn!=ctx.functions.end()&&fn->second.has_return)
       out<<indent<<"try { { std::ostringstream shay_call_output; shay_call_output<<std::setprecision(15)<<shay_fn_"<<method<<"(values)<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_call_output.str().c_str()); } } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(method)<<"]=shay_error.what(); throw; }\n";
      else
       out<<indent<<"try { shay_fn_"<<method<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(method)<<"]=shay_error.what(); throw; }\n";
    }
    break;
   }
   default:break;
  }
 }
}
bool write_translation(const BuildContext&ctx,const fs::path&path,bool add_main,const std::string&entry_symbol,
                       bool ui_runtime=false,const std::string&ui_token="",
                       const std::vector<std::pair<std::string,std::string>>&ui_events={},
                       const std::string&ui_page="",const fs::path&pyinit_runtime_header={}){
 std::ofstream out(path,std::ios::binary);if(!out)return false;
 out<<"#include <algorithm>\n#include <cmath>\n#include <chrono>\n#include <thread>\n#include <cstdio>\n#include <exception>\n#include <fstream>\n#include <filesystem>\n#include <cerrno>\n#include <cstdint>\n#include <cstring>\n#ifdef _WIN32\n#include <winsock2.h>\n#include <ws2tcpip.h>\n#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#include <windows.h>\n#include <process.h>\n#else\n#include <sys/types.h>\n#include <sys/wait.h>\n#include <sys/select.h>\n#include <sys/socket.h>\n#include <netinet/in.h>\n#include <arpa/inet.h>\n#include <unistd.h>\n#endif\n#include <iomanip>\n#include <iostream>\n#include <sstream>\n#include <stdexcept>\n#include <string>\n#include <unordered_map>\n#include <unordered_set>\n#include <utility>\n#include <vector>\n#include <mutex>\n#include <cstdlib>\n";
 if(ctx.has_python_blocks)out<<"#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#include \""<<pyinit_runtime_header.generic_string()<<"\"\n";
 out<<"struct ShayExit {};\n"
       "struct ShayError : std::runtime_error { std::string category; std::size_t line; ShayError(std::string c, std::string m, std::size_t l) : std::runtime_error(c + \": \" + m), category(std::move(c)), line(l) {} };\n"
       "static int shay_run_process(const std::string& program, const std::vector<std::string>& arguments) {\n"
       " std::vector<std::string> storage; storage.reserve(arguments.size()+1); storage.push_back(program); storage.insert(storage.end(),arguments.begin(),arguments.end());\n"
       " std::vector<char*> argv; argv.reserve(storage.size()+1); for(auto& arg:storage) argv.push_back(const_cast<char*>(arg.c_str())); argv.push_back(nullptr);\n"
       "#ifdef _WIN32\n"
       " const std::intptr_t result=_spawnvp(_P_WAIT,program.c_str(),argv.data()); return result<0?127:static_cast<int>(result);\n"
       "#else\n"
       " const pid_t child=fork(); if(child<0)return 127; if(child==0){execvp(program.c_str(),argv.data());_exit(127);} int status=0; while(waitpid(child,&status,0)<0){if(errno!=EINTR)return 127;} if(WIFEXITED(status))return WEXITSTATUS(status); if(WIFSIGNALED(status))return 128+WTERMSIG(status); return 127;\n"
       "#endif\n"
       "}\n";
 if(add_main){
  out<<"[[maybe_unused]] static std::unordered_map<std::string,std::vector<std::string>> shay_lists;\n"
        "[[maybe_unused]] static std::unordered_map<std::string,std::vector<std::pair<std::string,std::string>>> shay_maps;\n"
        "[[maybe_unused]] static std::unordered_map<std::string,std::vector<std::string>> shay_sets;\n"
        "static std::unordered_map<std::string,std::string> shay_failures;\n"
        "static std::unordered_set<std::string> shay_handled_failures;\n"
        "static std::unordered_map<std::string,std::string> shay_ui_values;\n"
        "static thread_local std::string* shay_ui_capture=nullptr;\n";
 }else{
  out<<"inline std::unordered_map<std::string,std::vector<std::string>> shay_lists;\n"
        "inline std::unordered_map<std::string,std::vector<std::pair<std::string,std::string>>> shay_maps;\n"
        "inline std::unordered_map<std::string,std::vector<std::string>> shay_sets;\n"
        "inline std::unordered_map<std::string,std::string> shay_failures;\n"
        "inline std::unordered_set<std::string> shay_handled_failures;\n"
        "inline std::unordered_map<std::string,std::string> shay_ui_values;\n"
        "inline thread_local std::string* shay_ui_capture=nullptr;\n";
 }
 out<<"static bool shay_failed(const std::string& name){auto it=shay_failures.find(name);if(it==shay_failures.end())return false;shay_handled_failures.insert(name);return true;}\n"
       "static double shay_number(const std::unordered_map<std::string,std::string>& values,const std::string& name){auto it=values.find(name);if(it==values.end())throw std::runtime_error(\"unknown numeric value '\"+name+\"'\");std::size_t used=0;double value=std::stod(it->second,&used);if(used!=it->second.size())throw std::runtime_error(\"value '\"+name+\"' is not numeric\");return value;}\n"
        "static std::string shay_format_number(double value){std::ostringstream out;out<<std::setprecision(15)<<value;return out.str();}\n"
        "static double shay_require_integer(double value,const std::string& name){if(std::floor(value)!=value)throw std::runtime_error(\"integer variable '\"+name+\"' cannot hold a decimal value\");return value;}\n"
       "static double shay_div(double left,double right){if(right==0.0)throw std::runtime_error(\"division by zero\");return left/right;}\n"
       "static bool shay_embedded_contains(const std::string& value,const std::string& contents){std::istringstream input(contents);std::string line;while(std::getline(input,line)){if(!line.empty()&&line.back()=='\\r')line.pop_back();if(!line.empty()&&line==value)return true;}return false;}\n"

       "static std::string shay_interpolate(const std::string& source,const std::unordered_map<std::string,std::string>& values){std::string result;for(std::size_t i=0;i<source.size();){if(i+1<source.size()&&source[i]=='+'&&source[i+1]=='_'){auto end=source.find(\"_+\",i+2);if(end!=std::string::npos){std::string name=source.substr(i+2,end-i-2);bool valid=!name.empty()&&((name[0]>='A'&&name[0]<='Z')||(name[0]>='a'&&name[0]<='z')||name[0]=='_');for(std::size_t j=1;valid&&j<name.size();++j){char c=name[j];valid=(c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_';}if(valid){auto value=values.find(name);if(value==values.end())throw std::runtime_error(\"unknown interpolation variable '\"+name+\"'\");result+=(!value->second.empty()&&value->second[0]==2?std::string(\"undef\"):value->second);i=end+2;continue;}}}result.push_back(source[i++]);}return result;}\n"
       "static void shay_runtime_write(const char* text) { if(text){if(shay_ui_capture)shay_ui_capture->append(text);else{std::fputs(text,stdout);std::fflush(stdout);}} }\n";
 out << R"SHAY(
#ifdef _WIN32
static void shay_collect_registry_dwords(HKEY root,const std::string&subkey,std::unordered_set<std::uint32_t>&found,REGSAM view,unsigned depth=0){
 if(depth>256)return;
 HKEY key=nullptr;
 if(RegOpenKeyExA(root,subkey.c_str(),0,KEY_READ|view,&key)!=ERROR_SUCCESS)return;
 DWORD count=0,maxname=0,maxdata=0,subcount=0,maxsub=0;
 RegQueryInfoKeyA(key,nullptr,nullptr,nullptr,&subcount,&maxsub,nullptr,&count,&maxname,&maxdata,nullptr,nullptr);
 std::vector<char> name(static_cast<std::size_t>(maxname)+2);
 std::vector<BYTE> data(std::max<DWORD>(maxdata,sizeof(DWORD)));
 for(DWORD i=0;i<count;++i){DWORD nl=static_cast<DWORD>(name.size()),dl=static_cast<DWORD>(data.size()),type=0;
  if(RegEnumValueA(key,i,name.data(),&nl,nullptr,&type,data.data(),&dl)==ERROR_SUCCESS&&type==REG_DWORD&&dl==sizeof(DWORD)){DWORD v=0;std::memcpy(&v,data.data(),sizeof(v));found.insert(v);}
 }
 std::vector<char> child(static_cast<std::size_t>(maxsub)+2);
 for(DWORD i=0;i<subcount;++i){DWORD nl=static_cast<DWORD>(child.size());
  if(RegEnumKeyExA(key,i,child.data(),&nl,nullptr,nullptr,nullptr,nullptr)==ERROR_SUCCESS)shay_collect_registry_dwords(key,std::string(child.data(),nl),found,view,depth+1);
 }
 RegCloseKey(key);
}
static bool shay_registry_has_all_dwords(const std::vector<std::uint32_t>&values){
 std::unordered_set<std::uint32_t> found;
 const HKEY roots[]={HKEY_CLASSES_ROOT,HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE,HKEY_USERS,HKEY_CURRENT_CONFIG,HKEY_PERFORMANCE_DATA};
 const REGSAM views[]={KEY_WOW64_64KEY,KEY_WOW64_32KEY};
 for(HKEY root:roots)for(REGSAM view:views)shay_collect_registry_dwords(root,"",found,view);
 for(auto value:values)if(!found.count(value))return false;
 return true;
}
#else
static bool shay_registry_has_all_dwords(const std::vector<std::uint32_t>&){return false;}
#endif
)SHAY";

 if(ctx.has_python_blocks){
  out<<"static const std::vector<std::pair<std::string,std::string>> shay_pyinit_resources = {\n";
  for(const auto&resource:ctx.pyinit_resources){
   const std::string encoded=pyinit_hex_encode(resource.second);
   out<<" {"<<cpp_string(resource.first)<<",";
   bool first_chunk=true;
   for(std::size_t offset=0;offset<encoded.size();offset+=16000){
    if(first_chunk){out<<"std::string("<<cpp_string(encoded.substr(offset,16000))<<")";first_chunk=false;}
    else out<<" + "<<cpp_string(encoded.substr(offset,16000));
   }
   if(first_chunk)out<<"std::string()";
   out<<"},\n";
  }
  out<<"};\n"
       "static bool shay_pyinit_decode_hex(const std::string&value,std::string&decoded){if(value.size()%2)return false;auto digit=[](char c)->int{if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;};decoded.clear();decoded.reserve(value.size()/2);for(std::size_t i=0;i<value.size();i+=2){int hi=digit(value[i]),lo=digit(value[i+1]);if(hi<0||lo<0)return false;decoded.push_back(static_cast<char>((hi<<4)|lo));}return true;}\n"
       "static std::filesystem::path shay_pyinit_runtime_directory;\n"
       "static bool shay_pyinit_extract_runtime(){if(!shay_pyinit_runtime_directory.empty())return true;std::error_code ec;auto root=std::filesystem::temp_directory_path(ec);if(ec)return false;root/=std::string(\"shay-pyinit-\")+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());std::filesystem::create_directories(root,ec);if(ec)return false;for(const auto&resource:shay_pyinit_resources){std::string bytes;if(!shay_pyinit_decode_hex(resource.second,bytes)){std::filesystem::remove_all(root,ec);return false;}auto destination=(root/std::filesystem::path(resource.first)).lexically_normal();std::filesystem::create_directories(destination.parent_path(),ec);if(ec){std::filesystem::remove_all(root,ec);return false;}std::ofstream file(destination,std::ios::binary|std::ios::trunc);if(!file){std::filesystem::remove_all(root,ec);return false;}file.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));if(!file){std::filesystem::remove_all(root,ec);return false;}\n"
#ifndef _WIN32
       "if(resource.first==\"python.exe\"){std::filesystem::permissions(destination,std::filesystem::perms::owner_read|std::filesystem::perms::owner_write|std::filesystem::perms::owner_exec,std::filesystem::perm_options::replace,ec);if(ec){std::filesystem::remove_all(root,ec);return false;}}\n"
#endif
       "}shay_pyinit_runtime_directory=root;return true;}\n"
       "struct ShayPyInitCleanup{~ShayPyInitCleanup(){if(!shay_pyinit_runtime_directory.empty()){std::error_code ec;std::filesystem::remove_all(shay_pyinit_runtime_directory,ec);}}};\n"
       "static ShayPyInitCleanup shay_pyinit_cleanup;\n"
       "static shay::PythonSession shay_python_session;\n"
       "static void shay_execute_python(const std::string&encoded){std::string code;if(!shay_pyinit_decode_hex(encoded,code))throw std::runtime_error(\"Python: invalid encoded Python block\");if(!shay_pyinit_extract_runtime())throw std::runtime_error(\"Python: cannot extract embedded PyInit runtime\");std::string error;if(!shay_python_session.start(shay_pyinit_runtime_directory,error))throw std::runtime_error(\"Python: \"+error);if(!shay_python_session.execute(code,error,[](const std::string&prompt){if(!prompt.empty())shay_runtime_write(prompt.c_str());std::string entered;std::getline(std::cin,entered);return entered;},[](const std::string&output){if(!output.empty())shay_runtime_write(output.c_str());}))throw std::runtime_error(\"Python: \"+(error.empty()?std::string(\"Python block failed\"):error));}\n";
 }
 out<<"static std::string shay_log_name = "<<cpp_string(ctx.log_file_name)<<";\n"
    "static std::string shay_log_extension = "<<cpp_string(ctx.log_file_extension)<<";\n"
    "static std::string shay_log_path(){std::string path=shay_log_name;auto slash=path.find_last_of(\"/\\\\\");auto dot=path.find_last_of('.');if(dot!=std::string::npos&&(slash==std::string::npos||dot>slash))path.erase(dot);return path+shay_log_extension;}\n"
    "static void shay_log(const std::string& message){const std::string path=shay_log_path();std::ofstream stream(path,std::ios::binary|std::ios::app);if(!stream)throw std::runtime_error(\"cannot open Shay log file: \"+path);stream.write(message.data(),static_cast<std::streamsize>(message.size()));if(message.empty()||message.back()!='\\n')stream.put('\\n');if(!stream)throw std::runtime_error(\"cannot write Shay log file: \"+path);}\n";
 for(const auto&s:ctx.statements)if(s.kind==shay::StatementKind::DeclareFunction){
  out<<"static "<<(s.has_return?"double":"void")<<" shay_fn_"<<s.name<<"(std::unordered_map<std::string,std::string>& global_values";
  for(const auto&p:s.parameters)out<<", double "<<p;
  out<<");\n";
 }
 for(const auto&s:ctx.statements)if(s.kind==shay::StatementKind::DeclareFunction){
  out<<"static "<<(s.has_return?"double":"void")<<" shay_fn_"<<s.name<<"(std::unordered_map<std::string,std::string>& global_values";
  for(const auto&p:s.parameters)out<<", double "<<p;
  out<<") {\n auto values = global_values;\n";
  for(const auto&p:s.parameters)out<<" values["<<cpp_string(p)<<"] = std::to_string("<<p<<");\n";
  if(s.has_return&&s.body.empty())out<<" return ("<<cpp_expression(s.value)<<");\n";
  else{
   emit_body(out,s.body,ctx," ",s.name);
   if(s.has_return)out<<" return 0;\n";
  }
  out<<"}\n";
 }
 if(ui_runtime){
  std::vector<std::pair<std::string,bool>> methods;
  std::unordered_set<std::string> emitted_methods;
  for(const auto&event:ui_events){
   auto fn=ctx.functions.find(event.second);
   if(fn!=ctx.functions.end()&&emitted_methods.insert(event.second).second)
    methods.emplace_back(event.second,fn->second.has_return);
  }
  shay::ui::runtime_codegen::emit(out,ui_token,methods,ui_page);
 }
 out<<"extern \"C\" int "<<entry_symbol<<"() {\n try {\n ";
 if(add_main)out<<"shay_ui_values.clear(); ";
 out<<"auto& values=shay_ui_values;\n";
 for(const auto&s:ctx.statements){
  switch(s.kind){
   case shay::StatementKind::InputVariable:
    if(!s.value.empty())out<<" shay_runtime_write("<<cpp_string(s.value)<<");\n";
    out<<" std::getline(std::cin, values["<<cpp_string(s.name)<<"]);\n";break;
   case shay::StatementKind::LogFileExtension:
    if(s.dynamic_value)out<<" { auto it=values.find("<<cpp_string(s.name)<<"); if(it==values.end())throw std::runtime_error(std::string("<<cpp_string("unknown log extension variable '")<<")+"<<cpp_string(s.name)<<"+"<<cpp_string("'")<<"); shay_log_extension=it->second; }\n";
    else out<<" shay_log_extension="<<cpp_string(s.value)<<";\n";
    out<<" if(shay_log_extension.empty()||shay_log_extension[0]!='.'||shay_log_extension.find_first_not_of(\".abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-\")!=std::string::npos)throw std::runtime_error(\"invalid log file extension\");\n";break;
   case shay::StatementKind::LogFileName:
    if(s.dynamic_value)out<<" { auto it=values.find("<<cpp_string(s.name)<<"); if(it==values.end())throw std::runtime_error(std::string("<<cpp_string("unknown log filename variable '")<<")+"<<cpp_string(s.name)<<"+"<<cpp_string("'")<<"); shay_log_name=it->second; }\n";
    else out<<" shay_log_name="<<cpp_string(s.value)<<";\n";
    out<<" if(shay_log_name.empty())throw std::runtime_error(\"log filename cannot be empty\");\n";break;
   case shay::StatementKind::Declare:{
    if(s.map_value){
     out<<" shay_maps["<<cpp_string(s.name)<<"] = {";
     for(std::size_t i=0;i<s.map_items.size();++i){if(i)out<<", ";out<<"{"<<cpp_string(s.map_items[i].first)<<", "<<cpp_string(s.map_items[i].second)<<"}";}
     out<<"}; shay_sets.erase("<<cpp_string(s.name)<<"); shay_lists.erase("<<cpp_string(s.name)<<"); values.erase("<<cpp_string(s.name)<<");\n";
    }else if(s.set_value){
     out<<" shay_sets["<<cpp_string(s.name)<<"] = {";
     std::unordered_set<std::string> unique_items;
     bool first_item=true;
     for(const auto&item:s.list_items)if(unique_items.insert(item).second){if(!first_item)out<<", ";out<<cpp_string(item);first_item=false;}
     out<<"}; shay_maps.erase("<<cpp_string(s.name)<<"); shay_lists.erase("<<cpp_string(s.name)<<"); values.erase("<<cpp_string(s.name)<<");\n";
    }else if(s.list_value){
     out<<" shay_lists["<<cpp_string(s.name)<<"] = {";
     for(std::size_t i=0;i<s.list_items.size();++i){if(i)out<<", ";out<<cpp_string(s.list_items[i]);}
     out<<"}; shay_maps.erase("<<cpp_string(s.name)<<"); shay_sets.erase("<<cpp_string(s.name)<<"); values.erase("<<cpp_string(s.name)<<");\n";
    }else{
     std::string value=s.value;if(!value.empty()&&value.front()==StringMarker)value.erase(value.begin());
     out<<" shay_lists.erase("<<cpp_string(s.name)<<"); shay_maps.erase("<<cpp_string(s.name)<<"); shay_sets.erase("<<cpp_string(s.name)<<"); values["<<cpp_string(s.name)<<"] = "<<cpp_string(value)<<";\n";
    }
    break;
   }
   case shay::StatementKind::Osec:
    out<<" { const double shay_osec_seconds = "<<cpp_expression(s.value)<<"; if(!std::isfinite(shay_osec_seconds)||shay_osec_seconds<0) throw std::runtime_error(\"osec duration must be a finite, non-negative number\"); std::this_thread::sleep_for(std::chrono::duration<double>(shay_osec_seconds)); }\n";break;
   case shay::StatementKind::ForLoop:{
     if(s.is_app_launch){
      out<<" { const int shay_launch_status=shay_run_process("<<cpp_string(s.path)<<", {}); ";
      if(!s.error_category.empty())out<<"if(shay_launch_status!=0) shay_failures["<<cpp_string(s.error_category)<<"]="<<cpp_string("application launch failed: "+s.path)<<"; else shay_failures.erase("<<cpp_string(s.error_category)<<"); ";
      out<<"if("<<cpp_condition(s.condition)<<") {\n";
      emit_body(out,s.body,ctx,"   ");
      out<<" } if(shay_launch_status==0) { shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<"); try { shay_fn_"<<s.name<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; } } }\n";
      break;
     }
     std::string condition=s.condition;std::replace(condition.begin(),condition.end(),'{','<');std::replace(condition.begin(),condition.end(),'}','>');
     const std::string tail=s.update.substr(s.name.size());
     const char operation=tail.empty()?'?':tail.front();
     const std::string operand=tail.size()>1?tail.substr(1):"0";
     const std::string left="shay_number(values,"+cpp_string(s.name)+")";
     const std::string right=cpp_expression(operand);
     const std::string arithmetic=operation=='/'?"shay_div("+left+", "+right+")":left+" "+std::string(1,operation)+" ("+right+")";
     out<<" { values["<<cpp_string(s.name)<<"] = shay_format_number("<<(s.type_annotation=="integer"?"shay_require_integer("+cpp_expression(s.value)+","+cpp_string(s.name)+")":cpp_expression(s.value))<<");\n";
     out<<"  for (; "<<cpp_condition(condition)<<"; values["<<cpp_string(s.name)<<"] = shay_format_number("<<(s.type_annotation=="integer"?"shay_require_integer("+arithmetic+","+cpp_string(s.name)+")":arithmetic)<<")) {\n";
     emit_body(out,s.body,ctx,"   ");
     out<<"  }\n }\n";break;
    }
case shay::StatementKind::MapSet:
   case shay::StatementKind::MapRemove:
   case shay::StatementKind::SetAdd:
   case shay::StatementKind::SetRemove:
   case shay::StatementKind::SetContains:{
    if(s.kind==shay::StatementKind::MapSet||s.kind==shay::StatementKind::MapRemove){
     out<<" { auto m=shay_maps.find("<<cpp_string(s.name)<<"); if(m==shay_maps.end()) throw std::runtime_error("<<cpp_string("unknown map '"+s.name+"'")<<"); auto e=std::find_if(m->second.begin(),m->second.end(),[&](const auto&v){return v.first=="<<cpp_string(s.output_key)<<";}); ";
     if(s.kind==shay::StatementKind::MapSet)out<<"if(e==m->second.end()) m->second.push_back({"<<cpp_string(s.output_key)<<","<<cpp_string(s.value)<<"}); else e->second="<<cpp_string(s.value)<<"; ";
     else out<<"if(e==m->second.end()) throw std::runtime_error("<<cpp_string("unknown map key '"+s.output_key+"'")<<"); m->second.erase(e); ";
     out<<"}\n";
    }else{
     out<<" { auto set=shay_sets.find("<<cpp_string(s.name)<<"); if(set==shay_sets.end()) throw std::runtime_error("<<cpp_string("unknown set '"+s.name+"'")<<"); auto item=std::find(set->second.begin(),set->second.end(),"<<cpp_string(s.value)<<"); ";
     if(s.kind==shay::StatementKind::SetAdd)out<<"if(item==set->second.end()) set->second.push_back("<<cpp_string(s.value)<<"); ";
     else if(s.kind==shay::StatementKind::SetRemove)out<<"if(item==set->second.end()) throw std::runtime_error("<<cpp_string("unknown set item '"+s.value+"'")<<"); set->second.erase(item); ";
     else out<<"shay_runtime_write(item==set->second.end()?"<<cpp_string("false\n")<<":"<<cpp_string("true\n")<<"); ";
     out<<"}\n";
    }
    break;
   }
   case shay::StatementKind::ListAppend:
   case shay::StatementKind::ListSet:
   case shay::StatementKind::ListRemove:{
    out<<" { auto it=shay_lists.find("<<cpp_string(s.name)<<"); if(it==shay_lists.end()) throw std::runtime_error("<<cpp_string("unknown list '"+s.name+"'")<<"); ";
    if(s.kind==shay::StatementKind::ListAppend)out<<"it->second.push_back("<<cpp_string(s.value)<<"); ";
    else if(s.kind==shay::StatementKind::ListSet)out<<"if("<<s.list_index<<" >= it->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+s.name+"'")<<"); it->second["<<s.list_index<<"]="<<cpp_string(s.value)<<"; ";
    else out<<"if("<<s.list_index<<" >= it->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+s.name+"'")<<"); it->second.erase(it->second.begin()+"<<s.list_index<<"); ";
    out<<"}\n";break;
   }
   case shay::StatementKind::FileRead:
    out<<"{ std::ifstream shay_file("<<cpp_string(s.path)<<", std::ios::binary); if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot read file '"+s.path+"'")<<", "<<s.line<<"); std::ostringstream shay_contents; shay_contents<<shay_file.rdbuf(); values["<<cpp_string(s.name)<<"]=shay_contents.str(); }\n";break;
   case shay::StatementKind::FileWrite:
   case shay::StatementKind::FileAppend:
    out<<"{ std::ofstream shay_file("<<cpp_string(s.path)<<", std::ios::binary | "<<(s.kind==shay::StatementKind::FileAppend?"std::ios::app":"std::ios::trunc")<<"); if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot write file '"+s.path+"'")<<", "<<s.line<<"); shay_file<<"<<cpp_string(s.value)<<"; if(!shay_file) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("failed while writing file '"+s.path+"'")<<", "<<s.line<<"); }\n";break;
   case shay::StatementKind::FileExists:
    out<<"shay_runtime_write(std::filesystem::exists("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<");\n";break;
   case shay::StatementKind::FileDelete:
    out<<"{ std::error_code ec; if(!std::filesystem::remove("<<cpp_string(s.path)<<",ec)||ec) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot delete file '"+s.path+"'")<<", "<<s.line<<"); }\n";break;
   case shay::StatementKind::DirectoryCreate:
    out<<"{ std::error_code ec; std::filesystem::create_directories("<<cpp_string(s.path)<<",ec); if(ec) throw ShayError("<<cpp_string("io")<<", "<<cpp_string("cannot create directory '"+s.path+"'")<<", "<<s.line<<"); shay_runtime_write(std::filesystem::is_directory("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<"); }\n";break;
   case shay::StatementKind::DirectoryExists:
    out<<"shay_runtime_write(std::filesystem::is_directory("<<cpp_string(s.path)<<")?"<<cpp_string("true\n")<<":"<<cpp_string("false\n")<<");\n";break;
   case shay::StatementKind::PythonBlock:
    out<<" shay_execute_python("<<cpp_string(s.python_code)<<");\n";break;
   case shay::StatementKind::RegistryExec:
#ifdef _WIN32
    out<<"if(shay_run_process("<<cpp_string("reg")<<", {"<<cpp_string("import")<<", "<<cpp_string(s.path)<<"})!=0) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("failed to import '"+s.path+"'")<<", "<<s.line<<");\n";
#else
    out<<"throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("Registry import is Windows-only")<<", "<<s.line<<");\n";
#endif
    break;
   case shay::StatementKind::RegistryCheck:
    out<<"if(!shay_registry_has_all_dwords({";
    for(std::size_t i=0;i<s.hex_values.size();++i){if(i)out<<", ";out<<"static_cast<std::uint32_t>("<<s.hex_values[i]<<")";}
    out<<"})) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("one or more requested DWORD values were not found")<<", "<<s.line<<");\n";
    break;
   case shay::StatementKind::ProcessRun:{
    if(s.is_app_launch){
     out<<"{ const int shay_launch_status=shay_run_process("<<cpp_string(s.path)<<", {";
     for(std::size_t i=0;i<s.arguments.size();++i){if(i)out<<", ";out<<cpp_string(s.arguments[i]);}
     out<<"}); if(shay_launch_status!=0) throw ShayError("<<cpp_string("process")<<", "<<cpp_string("application launch failed: "+s.path)<<", "<<s.line<<"); }\n";
    }else{
     out<<"shay_runtime_write((std::to_string(shay_run_process("<<cpp_string(s.path)<<", {";
     for(std::size_t i=0;i<s.arguments.size();++i){if(i)out<<", ";out<<cpp_string(s.arguments[i]);}
     out<<"})) + "<<cpp_string("\n")<<").c_str());\n";
    }
    break;
   }
   case shay::StatementKind::ThrowError:
    out<<" throw ShayError("<<cpp_string(s.error_category)<<", "<<cpp_string(s.value)<<", "<<s.line<<");\n";break;
   case shay::StatementKind::TryCatch:
    out<<" try {\n";
    emit_body(out,s.body,ctx,"    ");
    out<<" } catch(const ShayError& shay_error) { values["<<cpp_string(s.name)<<"] = shay_error.what(); } catch(const std::exception& shay_error) { values["<<cpp_string(s.name)<<"] = std::string("<<cpp_string("runtime: ")<<") + shay_error.what(); }\n";
    emit_body(out,s.else_body,ctx,"");
    break;
   case shay::StatementKind::If:
    out<<" if ("<<cpp_condition(s.condition,s.embedded_resources)<<") {\n";
    emit_body(out,s.body,ctx," ");
    out<<" }";
    if(!s.else_body.empty()){out<<" else {\n";emit_body(out,s.else_body,ctx," ");out<<" }";}
    out<<"\n";break;
   case shay::StatementKind::OutputText:
    out<<" shay_runtime_write((shay_interpolate("<<cpp_string(s.value)<<", values) + "<<cpp_string("\n")<<").c_str());\n";break;
   case shay::StatementKind::LogText:
    out<<" shay_log(shay_interpolate("<<cpp_string(s.value)<<", values));\n";break;
   case shay::StatementKind::OutputTextExit:
    out<<" shay_runtime_write((shay_interpolate("<<cpp_string(s.value)<<", values) + "<<cpp_string("\n")<<").c_str()); throw ShayExit{};\n";break;
   case shay::StatementKind::OutputValue:
    for(const auto&name:s.output_names){
     if(s.output_indexed)
      out<<" { auto list=shay_lists.find("<<cpp_string(name)<<"); if(list==shay_lists.end()) throw std::runtime_error("<<cpp_string("unknown list '"+name+"'")<<"); if("<<s.list_index<<" >= list->second.size()) throw std::out_of_range("<<cpp_string("list index out of range for '"+name+"'")<<"); shay_runtime_write((list->second["<<s.list_index<<"] + "<<cpp_string("\n")<<").c_str()); }\n";
     else if(s.output_keyed)
      out<<" { auto m=shay_maps.find("<<cpp_string(name)<<"); if(m==shay_maps.end()) throw std::runtime_error("<<cpp_string("unknown map '"+name+"'")<<"); auto e=std::find_if(m->second.begin(),m->second.end(),[&](const auto&v){return v.first=="<<cpp_string(s.output_key)<<";}); if(e==m->second.end()) throw std::runtime_error("<<cpp_string("unknown map key '"+s.output_key+"'")<<"); shay_runtime_write((e->second + "<<cpp_string("\n")<<").c_str()); }\n";
     else
      out<<" { auto m=shay_maps.find("<<cpp_string(name)<<"); auto set=shay_sets.find("<<cpp_string(name)<<"); auto list=shay_lists.find("<<cpp_string(name)<<"); if(m!=shay_maps.end()) { for(const auto& e:m->second) shay_runtime_write((e.first + "<<cpp_string(" = ")<<" + e.second + "<<cpp_string("\n")<<").c_str()); } else if(set!=shay_sets.end()) { for(const auto& v:set->second) shay_runtime_write((v + "<<cpp_string("\n")<<").c_str()); } else if(list!=shay_lists.end()) { for(const auto& v:list->second) shay_runtime_write((v + "<<cpp_string("\n")<<").c_str()); } else { auto v=values.find("<<cpp_string(name)<<"); if(v==values.end()) throw std::runtime_error("<<cpp_string("unknown variable '"+name+"'")<<"); shay_runtime_write(((v->second.size()>0&&v->second[0]==2?std::string("<<cpp_string("undef")<<"):v->second) + "<<cpp_string("\n")<<").c_str()); } }\n";
    }
    break;
   case shay::StatementKind::OutputCall:{
    auto fn=ctx.functions.find(s.name);if(fn==ctx.functions.end())break;
    out<<" shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<");\n";
    out<<" try {\n";
    if(fn->second.has_return)out<<"  { std::ostringstream shay_call_output; shay_call_output<<std::setprecision(15)<<";
    out<<(fn->second.has_return?"   ":"  ")<<"shay_fn_"<<s.name<<"(values";
    for(const auto&arg:s.arguments)out<<", "<<cpp_expression(arg);
    out<<")";
    if(fn->second.has_return)out<<"; shay_call_output<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_call_output.str().c_str()); }";
    out<<";\n";
    out<<" } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); }\n";
    break;
   }
   case shay::StatementKind::DoFunction:{
    auto fn=ctx.functions.find(s.name);if(fn==ctx.functions.end())break;
    out<<" shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<");\n";
     if(fn->second.has_return)
      out<<" try { { std::ostringstream shay_call_output; shay_call_output<<std::setprecision(15)<<shay_fn_"<<s.name<<"(values)<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_call_output.str().c_str()); } } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); }\n";
     else
      out<<" try { shay_fn_"<<s.name<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); }\n";
    break;
   }
   case shay::StatementKind::ExecuteClass:{
    auto klass=ctx.classes.find(s.name);if(klass==ctx.classes.end())break;
    for(const auto&method:klass->second){
     out<<" shay_failures.erase("<<cpp_string(method)<<"); shay_handled_failures.erase("<<cpp_string(method)<<");\n";
      auto fn=ctx.functions.find(method);
      if(fn!=ctx.functions.end()&&fn->second.has_return)
       out<<" try { { std::ostringstream shay_call_output; shay_call_output<<std::setprecision(15)<<shay_fn_"<<method<<"(values)<<"<<cpp_string("\n")<<"; shay_runtime_write(shay_call_output.str().c_str()); } } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(method)<<"]=shay_error.what(); }\n";
      else
       out<<" try { shay_fn_"<<method<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(method)<<"]=shay_error.what(); }\n";
    }
    break;
   }
   default:break;
  }
 }
 out<<" for(const auto& failure : shay_failures) if(!shay_handled_failures.count(failure.first)){std::fprintf(stderr,\"Shay function '%s' failed: %s\\n\",failure.first.c_str(),failure.second.c_str());return 1;}\n"
       " return 0;\n } catch(const ShayExit&) { return 1; }\n"
       " catch(const std::exception& error) { std::fprintf(stderr,\"Shay runtime error: %s\\n\",error.what()); return 1; }\n}\n";
 if(!add_main&&entry_symbol!="shay_program_entry")
  out<<"#if defined(__GNUC__) || defined(__clang__)\n"
        "extern \"C\" int shay_program_entry() __attribute__((weak));\n"
        "extern \"C\" int shay_program_entry(){return "<<entry_symbol<<"();}\n"
        "#endif\n";
 if(add_main){if(ui_runtime)out<<"int main(){int result=shay_program_entry();if(result!=0)return result;return shay_ui_serve();}\n";else out<<"int main(){return shay_program_entry();}\n";}
 return static_cast<bool>(out);
}
bool diagnostics_color_enabled(){
 const char*no_color=std::getenv("NO_COLOR");
 if(no_color&&*no_color)return false;
 const char*clicolor=std::getenv("CLICOLOR");
 if(clicolor&&std::string(clicolor)=="0")return false;
 const char*term=std::getenv("TERM");
 if(term&&std::string(term)=="dumb")return false;
 const char*force=std::getenv("CLICOLOR_FORCE");
 if(force&&*force&&std::string(force)!="0")return true;
#ifdef _WIN32
 return _isatty(_fileno(stderr))!=0;
#else
 return isatty(fileno(stderr))!=0;
#endif
}
void print_diagnostics(const BuildContext&ctx){
 const bool color=diagnostics_color_enabled();
 constexpr const char*reset="\033[0m";
 constexpr const char*location_color="\033[1;36m";
 constexpr const char*warning_color="\033[1;33m";
 constexpr const char*error_color="\033[1;31m";
 for(const auto&d:ctx.diagnostics){
  const char*severity_color=d.warning?warning_color:error_color;
  std::cerr<<(color?location_color:"")<<d.file.string()<<':'<<d.line<<':'<<d.column
           <<(color?reset:"")<<": "
           <<(color?severity_color:"")<<(d.warning?"warning":"error")
           <<(color?reset:"")<<": "<<d.message<<'\n';
  if(!d.source_line.empty()){
   std::cerr<<"    "<<d.source_line<<'\n'<<"    ";
   for(std::size_t i=0;i+1<d.column&&i<d.source_line.size();++i)
    std::cerr<<(d.source_line[i]=='\t'?'\t':' ');
   const std::size_t width=d.length?d.length:1;
   if(color)std::cerr<<severity_color;
   for(std::size_t i=1;i<width;++i)std::cerr<<'~';
   std::cerr<<'^'<<(color?reset:"")<<'\n';
  }
 }
}
} // namespace

int main(int argc,char**argv){
 bool warn_all=false,warn_extra=false;std::string optimization="2";
 std::vector<std::string> positional;
 for(int i=1;i<argc;++i){
  const std::string arg=argv[i];
  if(arg=="--shaywall")warn_all=true;
  else if(arg=="--shaywextra")warn_extra=true;
  else if(arg=="--shayo0")optimization="0";
  else if(arg=="--shayo1")optimization="1";
  else if(arg=="--shayo2")optimization="2";
  else if(arg=="--shayo3")optimization="3";
  else positional.push_back(arg);
 }
 if(!positional.empty()&&positional[0]=="-et"){
  std::cerr<<"shlang: -et has been replaced by shentrypak; use 'shentrypak source.shay -o output.shpak'\n";return 2;
 }
 if(positional.size()==1&&positional[0]=="--version"){std::cout<<"shlang 0.4.0 (Shay compiler)\n";return 0;}
 if(positional.size()==1&&(positional[0]=="--help"||positional[0]=="-h")){
  std::cout<<"Usage:\n  shlang [Shay flags] -ob [output.sho] source.shay|source.shaz|source.shui [more sources ...]\n  shlang [Shay flags] -o  [output]     source.shay|source.shaz [more sources ...]\n  shlang [Shay flags] -o  [output]     program.sho [more.sho ...]   Link existing objects\n  shlang --version\n\n"

           <<"-ob compiles one or more source files into a .sho object; -o compiles source files or links .sho objects in order.\n"
           <<"Shay compiler flags (may appear anywhere):\n"
           <<"  --shaywall    Enable common Shay warnings, including unused variables\n"
           <<"  --shaywextra  Enable additional Shay warnings\n"
           <<"  --shayo0      Disable optimization (-O0)\n"
           <<"  --shayo1      Enable level 1 optimization (-O1)\n"
           <<"  --shayo2      Enable level 2 optimization (-O2; default)\n"
           <<"  --shayo3      Enable aggressive optimization (-O3)\n";
  return 0;
 }
 if(positional.size()<2){std::cerr<<"shlang: expected -ob or -o and an input file (try --help)\n";return 2;}
 const std::string mode=positional[0];if(mode!="-ob"&&mode!="-o"){std::cerr<<"shlang: unknown output mode: "<<mode<<'\n';return 2;}
 const bool object_mode=mode=="-ob";
 fs::path output;std::vector<fs::path> inputs;
 if(positional.size()==2)inputs.emplace_back(positional[1]);
 else{output=positional[1];for(std::size_t i=2;i<positional.size();++i)inputs.emplace_back(positional[i]);}
 if(inputs.empty()){std::cerr<<"shlang: no input files provided\n";return 2;}
 const bool link_mode=inputs.front().extension()==".sho";
 if(link_mode){
  if(object_mode){std::cerr<<"shlang: -ob requires a .shay or .shaz source file; use -o to link .sho files\n";return 2;}
  for(const auto&input:inputs)if(input.extension()!=".sho"){std::cerr<<"shlang: cannot mix .sho objects with source files in one link\n";return 2;}
  if(output.empty()){
   if(inputs.size()!=1){std::cerr<<"shlang: multiple .sho inputs require an explicit output path\n";return 2;}
   output=inputs.front().parent_path()/inputs.front().stem();
  }
  std::unordered_set<std::string> symbols;
  for(const auto&input:inputs)if(!symbols.insert(object_entry_symbol(input)).second){std::cerr<<"shlang: object files have colliding entry names (same filename stem)\n";return 2;}
  if(!validate_object_order(inputs))return 2;
 }else{
  if(output.empty()&&inputs.size()!=1){std::cerr<<"shlang: multiple source files require an explicit output path\n";return 2;}
  for(const auto&input:inputs)
   if(input.extension()!=".shay"&&input.extension()!=".shaz"&&input.extension()!=".shui"){std::cerr<<"shlang: source inputs must be .shay or .shaz files\n";return 2;}
  if(output.empty()){output=inputs.front().parent_path()/inputs.front().stem();if(object_mode)output+=".sho";}
  else if(object_mode&&output.extension()!=".sho"){std::cerr<<"shlang: -ob output must use the .sho extension\n";return 2;}
 }
#ifdef _WIN32
 if(!object_mode&&output.extension().empty())output += ".exe";
#endif
 if(link_mode){
  const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path wrapper=fs::temp_directory_path()/("shay-link-"+std::to_string(stamp)+".cpp");
  {std::ofstream out(wrapper,std::ios::binary);if(!out){std::cerr<<"shlang: cannot write temporary linker entry point\n";return 1;}
   out<<"#include <string>\n#include <vector>\n#include <utility>\n#include <unordered_map>\n#include <unordered_set>\n";
   for(const auto&input:inputs)out<<"extern \"C\" int "<<object_entry_symbol(input)<<"();\n";
   out<<"int main(){\n";
   for(const auto&input:inputs)out<<" if(int result="<<object_entry_symbol(input)<<"();result!=0)return result;\n";
   out<<" return 0;\n}\n";
  }
  const char*configured=std::getenv("CXX");const std::string cxx=configured&&*configured?configured:"c++";
  int status=0;
#ifdef _WIN32
  std::vector<std::string> arguments={cxx,"-std=c++20","-O"+optimization};
  arguments.push_back("-w");
  for(const auto&input:inputs)arguments.push_back(input.string());
  arguments.push_back(wrapper.string());arguments.push_back("-o");arguments.push_back(output.string());
  std::vector<const char*> compiler_argv;compiler_argv.reserve(arguments.size()+1);
  for(const auto&argument:arguments)compiler_argv.push_back(argument.c_str());
  compiler_argv.push_back(nullptr);
  status=static_cast<int>(_spawnvp(_P_WAIT,cxx.c_str(),compiler_argv.data()));
#else
  std::string command=shell_quote(cxx)+" -std=c++20 -O"+optimization+" ";
  command+="-w ";
  for(const auto&input:inputs)command+=shell_quote(input.string())+" ";
  command+=shell_quote(wrapper.string())+" -o "+shell_quote(output.string());
  status=std::system(command.c_str());
#endif
  std::error_code ignored;fs::remove(wrapper,ignored);
  if(status!=0){fs::remove(output,ignored);std::cerr<<"shlang: native linker failed\n";return 1;}
  std::cout<<"shlang: linked executable "<<output.string()<<" from "<<inputs.size()<<" .sho object(s)\n";return 0;
 }
 BuildContext context;
 for(const auto&input:inputs)load_file(input,context);
 ObjectVariableDependencies object_dependencies;
 if(object_mode)object_dependencies=collect_object_dependencies(context);
 if(context.has_python_blocks&&!context.pyinit_preprocessing_failed){
  const std::unordered_set<std::string>required={"python.exe","pyhost.py","python313.dll","python313.zip","python313._pth"};
  std::unordered_set<std::string>available;
  for(const auto&resource:context.pyinit_resources)available.insert(resource.first);
  std::vector<std::string>missing;
  for(const auto&name:required)if(!available.count(name))missing.push_back(name);
  if(!missing.empty()){
   std::string message="PyInit runtime package is missing required resource(s): ";
   for(std::size_t i=0;i<missing.size();++i){if(i)message+=", ";message+=missing[i];}
   diagnose(context,context.pyinit_first_file,context.pyinit_first_line,message);
  }
 }
 for(const auto&entry:context.pending_function_validation){
  const auto&file=entry.first;const auto&s=entry.second;
  std::unordered_set<std::string> parameters(s.parameters.begin(),s.parameters.end());
  if(s.has_return)validate_expression_names(context,file,s.line,s.value,parameters,"function '"+s.name+"' return expression");
  validate_body(context,file,s.body,parameters,"function body",s.name);
 }
 for(const auto&s:context.statements)
  if((s.kind==shay::StatementKind::LogFileExtension||s.kind==shay::StatementKind::LogFileName)&&s.dynamic_value&&!context.variables.count(s.name))
   diagnose(context,inputs.front(),s.line,"log configuration references unknown variable '"+s.name+"'");
 fs::path pyinit_runtime_header;
 if(context.has_python_blocks){
  std::error_code header_ec;const fs::path executable=fs::absolute(fs::path(argv[0]),header_ec);
  std::vector<fs::path>candidates;
  if(!header_ec){
   const auto parent=executable.parent_path();
   candidates.push_back(parent.parent_path()/"src"/"pyinit_runtime.hpp");
   candidates.push_back(parent.parent_path()/"share"/"shay"/"include"/"pyinit_runtime.hpp");
   candidates.push_back(parent/".."/"src"/"pyinit_runtime.hpp");
  }
  if(const char*path_environment=std::getenv("PATH")){
   const std::string paths(path_environment);
#ifdef _WIN32
   constexpr char path_separator=';';
#else
   constexpr char path_separator=':';
#endif
   std::size_t begin=0;
   while(begin<=paths.size()){
    const auto end=paths.find(path_separator,begin);
    const fs::path directory=paths.substr(begin,end==std::string::npos?std::string::npos:end-begin);
    if(!directory.empty()){
     candidates.push_back(directory.parent_path()/"share"/"shay"/"include"/"pyinit_runtime.hpp");
     candidates.push_back(directory.parent_path()/"src"/"pyinit_runtime.hpp");
    }
    if(end==std::string::npos)break;
    begin=end+1;
   }
  }
  std::error_code cwd_ec;const auto cwd=fs::current_path(cwd_ec);
  if(!cwd_ec)candidates.push_back(cwd/"src"/"pyinit_runtime.hpp");
  for(const auto&candidate:candidates)if(fs::is_regular_file(candidate,header_ec)&&!header_ec){pyinit_runtime_header=fs::absolute(candidate,header_ec);break;}
  if(pyinit_runtime_header.empty())diagnose(context,context.pyinit_first_file,context.pyinit_first_line,"cannot locate pyinit_runtime.hpp; install the Shay runtime headers and retry");
 }

 if(warn_all||warn_extra)warn_about_unused_variables(context);
 if(!context.diagnostics.empty()){
  print_diagnostics(context);
  for(const auto&diagnostic:context.diagnostics)if(!diagnostic.warning)return 1;
 }
 struct UiArtifact{fs::path path;std::string content;};
 std::vector<UiArtifact> ui_artifacts;
 std::vector<std::pair<std::string,std::string>> ui_event_bindings;
 bool has_shui=false;
 std::string ui_runtime_token;
 std::string ui_browser_page;
 if(!object_mode){
  for(const auto&input:inputs){
   if(input.extension()!=".shui")continue;
   std::ifstream app_file(input,std::ios::binary);
   if(!app_file){std::cerr<<"shlang: cannot reopen UI source '"<<input.string()<<"' for rendering\n";return 1;}
   const std::string app_source((std::istreambuf_iterator<char>(app_file)),{});
   has_shui=true;
   if(ui_runtime_token.empty())ui_runtime_token=std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(app_source.size());
   std::istringstream ui_lines(app_source);std::string ui_line;std::size_t ui_line_number=0,generated_id=0;
   const std::regex event_pattern(R"REGEX(\*#drawui\s+<'[^']+'>\s*(?:<<'([^']+)'>>)?\s*<:onclick=([A-Za-z_][A-Za-z0-9_]*):>)REGEX");
   const std::regex draw_pattern(R"REGEX(\*#drawui\s+<'[^']+'>)REGEX");
   while(std::getline(ui_lines,ui_line)){
    ++ui_line_number;if(!std::regex_search(ui_line,draw_pattern))continue;
    std::smatch id_match,event_match;
    const bool has_id=std::regex_search(ui_line,id_match,std::regex(R"REGEX(<<'([^']+)'>>)REGEX"));
    const std::string element_id=has_id?id_match[1].str():"shay-element-"+std::to_string(++generated_id);
    if(std::regex_search(ui_line,event_match,event_pattern)){
     const std::string method=event_match[2].str();auto function=context.functions.find(method);
     if(function==context.functions.end())diagnose(context,input,ui_line_number,"UI onclick references unknown Shay method '"+method+"'");
     else if(!function->second.parameters.empty())diagnose(context,input,ui_line_number,"UI event method '"+method+"' must not require arguments");
     else ui_event_bindings.emplace_back(element_id,method);
    }
   }
   std::smatch adapter_match;
   const std::regex adapter_pattern(R"REGEX(\*#uiContrl\s+"([^"]+\.shuil)")REGEX");
   if(!std::regex_search(app_source,adapter_match,adapter_pattern)){
    std::cerr<<input.string()<<":1: error: missing *#uiContrl adapter reference\n";return 1;
   }
   const fs::path adapter_path=input.parent_path()/adapter_match[1].str();
   std::ifstream adapter_file(adapter_path,std::ios::binary);
   if(!adapter_file){std::cerr<<input.string()<<":1: error: cannot open platform adapter '"<<adapter_path.string()<<"'\n";return 1;}
   const std::string adapter_source((std::istreambuf_iterator<char>(adapter_file)),{});
   shay::ui::language::AdapterConfig adapter;
   shay::ui::language::Result adapter_result;
   shay::ui::language::inspect_adapter(adapter_source,adapter,adapter_result);
   if(!adapter_result.ok()){
    for(const auto&diagnostic:adapter_result.diagnostics)
     std::cerr<<adapter_path.string()<<":"<<diagnostic.line<<": error: "<<diagnostic.message<<"\n";
    return 1;
   }
   std::string generated,generated_extension;
   shay::ui::language::Result generation_result;
   if(!shay::ui::language::generate_output(app_source,adapter,output.stem().string(),generated,generated_extension,generation_result,ui_runtime_token)){
    for(const auto&diagnostic:generation_result.diagnostics)
     std::cerr<<input.string()<<":"<<diagnostic.line<<": error: "<<diagnostic.message<<"\n";
    return 1;
   }
   fs::path generated_path=output;
   generated_path.replace_extension(generated_extension);
   ui_artifacts.push_back({generated_path,std::move(generated)});
   if(generated_extension==".html")ui_browser_page=fs::absolute(generated_path).string();
   if(generated_extension==".cs"){
    fs::path project_path=generated_path;project_path.replace_extension(".csproj");
    const std::string project="<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup>\n    <OutputType>WinExe</OutputType>\n    <TargetFramework>net8.0-windows</TargetFramework>\n    <UseWindowsForms>true</UseWindowsForms>\n    <EnableWindowsTargeting>true</EnableWindowsTargeting>\n    <OutputPath>.</OutputPath>\n    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>\n    <AssemblyName>"+output.stem().string()+"-ui</AssemblyName>\n    <ImplicitUsings>enable</ImplicitUsings>\n    <Nullable>enable</Nullable>\n  </PropertyGroup>\n</Project>\n";
    ui_artifacts.push_back({project_path,project});
   }
  }
 }
 const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();const fs::path temp=fs::temp_directory_path()/("shay-build-"+std::to_string(stamp)+".cpp");
 if(!write_translation(context,temp,!object_mode,object_mode?object_entry_symbol(output):"shay_program_entry",has_shui,ui_runtime_token,ui_event_bindings,ui_browser_page,pyinit_runtime_header)){std::cerr<<"shlang: cannot write temporary translation unit\n";return 1;}
 const char*configured=std::getenv("CXX");const std::string cxx=configured&&*configured?configured:"c++";
 int status=0;
#ifdef _WIN32
 const std::string compiler_leaf=fs::path(cxx).filename().string();
 const bool use_msvc=compiler_leaf=="cl"||compiler_leaf=="cl.exe";
 std::vector<std::string> arguments;
 if(use_msvc){
  arguments={cxx,"/nologo","/std:c++20","/EHsc",optimization=="0"?"/Od":"/O2","/W0"};
  if(object_mode){arguments.push_back("/c");arguments.push_back(temp.string());arguments.push_back("/Fo:"+output.string());}
  else{arguments.push_back(temp.string());if(has_shui)arguments.push_back("Ws2_32.lib");if(!object_mode)arguments.push_back("Advapi32.lib");arguments.push_back("/Fe:"+output.string());}
 }else{
  arguments={cxx,"-std=c++20","-O"+optimization,"-w"};
  if(object_mode)arguments.push_back("-c");
  arguments.push_back(temp.string());
  if(has_shui&&!object_mode)arguments.push_back("-lws2_32");if(!object_mode)arguments.push_back("-ladvapi32");
  arguments.push_back("-o");arguments.push_back(output.string());
 }
 std::vector<const char*> compiler_argv;compiler_argv.reserve(arguments.size()+1);
 for(const auto&argument:arguments)compiler_argv.push_back(argument.c_str());
 compiler_argv.push_back(nullptr);
 status=static_cast<int>(_spawnvp(_P_WAIT,cxx.c_str(),compiler_argv.data()));
#else
 std::string command=shell_quote(cxx)+" -std=c++20 -O"+optimization+" ";
 command+="-w ";
 command+=(object_mode?"-c ":"")+shell_quote(temp.string())+" ";
  if(has_shui&&!object_mode)command+="-pthread ";
  command+="-o "+shell_quote(output.string());
 status=std::system(command.c_str());
#endif
 std::error_code ignored;fs::remove(temp,ignored);
 if(status!=0){fs::remove(output,ignored);std::cerr<<"shlang: native compiler/linker failed\n";return 1;}
 if(object_mode&&!write_object_dependencies(output,object_dependencies)){
  fs::remove(output,ignored);
  std::cerr<<"shlang: cannot write .sho dependency metadata '"<<object_dependency_path(output).string()<<"'\n";
  return 1;
 }
 for(const auto&artifact:ui_artifacts){
  std::ofstream generated_file(artifact.path,std::ios::binary|std::ios::trunc);
  if(!generated_file){std::cerr<<"shlang: cannot write generated UI file '"<<artifact.path.string()<<"'\n";return 1;}
  generated_file.write(artifact.content.data(),static_cast<std::streamsize>(artifact.content.size()));
  if(!generated_file){std::cerr<<"shlang: failed while writing generated UI file '"<<artifact.path.string()<<"'\n";return 1;}
  if(!object_mode)std::cout<<"shlang: generated UI source "<<artifact.path.string()<<'\n';
 }
 if(!object_mode)std::cout<<"shlang: wrote executable "<<output.string()<<'\n';return 0;
}