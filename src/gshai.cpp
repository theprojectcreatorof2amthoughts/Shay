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
void validate_body(BuildContext&ctx,const fs::path&file,const std::vector<shay::Statement>&body,std::unordered_set<std::string> locals,const std::string&bodyLabel,const std::string&function_name=""){
 for(const auto&s:body){
  if(s.kind==shay::StatementKind::Declare&&(s.type_annotation=="integer"||s.type_annotation=="decimal")){
    validate_expression_names(ctx,file,s.line,s.value,locals,"numeric initializer");
    locals.insert(s.name);
   }else if(s.kind==shay::StatementKind::ForLoop){
      if(s.is_app_launch){
      out<<" { const int shay_launch_status=shay_run_process("<<cpp_string(s.path)<<", {}); ";
      if(!s.error_category.empty())out<<"if(shay_launch_status!=0) shay_failures["<<cpp_string(s.error_category)<<"]="<<cpp_string("application launch failed: "+s.path)<<"; else shay_failures.erase("<<cpp_string(s.error_category)<<"); ";
      out<<"if("<<cpp_condition(s.condition)<<") {\\n";
      emit_body(out,s.body,ctx,"  ");
      out<<" } if(shay_launch_status==0) { shay_failures.erase("<<cpp_string(s.name)<<"); shay_handled_failures.erase("<<cpp_string(s.name)<<"); try { shay_fn_"<<s.name<<"(values); } catch(const std::exception& shay_error) { shay_failures["<<cpp_string(s.name)<<"]=shay_error.what(); throw; } } }\\n";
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
    out<<indent<<"if(shay_run_process(\"reg\", {\"import\", "<<cpp_string(s.path)<<"})!=0) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("failed to import '"+s.path+"'")<<", "<<s.line<<");\n";
#else
    out<<indent<<"throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("Registry import is Windows-only")<<", "<<s.line<<");\n";
#endif
    break;
   case shay::StatementKind::RegistryCheck:
    out<<indent<<"if(!shay_registry_has_all_dwords({";
    for(std::size_t i=0;i<s.hex_values.size();++i){if(i)out<<", ";out<<"static_cast<std::uint32_t>("<<s.hex_values[i]<<")";}
    out<<"})) throw ShayError("<<cpp_string("registry")<<", "<<cpp_string("one or more requested DWORD values were not found")<<", "<<s.line<<");\\n";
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
  std::cerr<<"gshai: -et has been replaced by shentrypak; use 'shentrypak source.shay -o output.shpak'\n";return 2;
 }
 if(positional.size()==1&&positional[0]=="--version"){std::cout<<"gshai 0.4.0 (Shay compiler)\n";return 0;}
 if(positional.size()==1&&(positional[0]=="--help"||positional[0]=="-h")){
  std::cout<<"Usage:\n  gshai [Shay flags] -ob [output.sho] source.shay|source.shaz|source.shui [more sources ...]\n  gshai [Shay flags] -o  [output]     source.shay|source.shaz [more sources ...]\n  gshai [Shay flags] -o  [output]     program.sho [more.sho ...]   Link existing objects\n  gshai --version\n\n"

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
 if(positional.size()<2){std::cerr<<"gshai: expected -ob or -o and an input file (try --help)\n";return 2;}
 const std::string mode=positional[0];if(mode!="-ob"&&mode!="-o"){std::cerr<<"gshai: unknown output mode: "<<mode<<'\n';return 2;}
 const bool object_mode=mode=="-ob";
 fs::path output;std::vector<fs::path> inputs;
 if(positional.size()==2)inputs.emplace_back(positional[1]);
 else{output=positional[1];for(std::size_t i=2;i<positional.size();++i)inputs.emplace_back(positional[i]);}
 if(inputs.empty()){std::cerr<<"gshai: no input files provided\n";return 2;}
 const bool link_mode=inputs.front().extension()==".sho";
 if(link_mode){
  if(object_mode){std::cerr<<"gshai: -ob requires a .shay or .shaz source file; use -o to link .sho files\n";return 2;}
  for(const auto&input:inputs)if(input.extension()!=".sho"){std::cerr<<"gshai: cannot mix .sho objects with source files in one link\n";return 2;}
  if(output.empty()){
   if(inputs.size()!=1){std::cerr<<"gshai: multiple .sho inputs require an explicit output path\n";return 2;}
   output=inputs.front().parent_path()/inputs.front().stem();
  }
  std::unordered_set<std::string> symbols;
  for(const auto&input:inputs)if(!symbols.insert(object_entry_symbol(input)).second){std::cerr<<"gshai: object files have colliding entry names (same filename stem)\n";return 2;}
 }else{
  if(output.empty()&&inputs.size()!=1){std::cerr<<"gshai: multiple source files require an explicit output path\n";return 2;}
  for(const auto&input:inputs)
   if(input.extension()!=".shay"&&input.extension()!=".shaz"&&input.extension()!=".shui"){std::cerr<<"gshai: source inputs must be .shay or .shaz files\n";return 2;}
  if(output.empty()){output=inputs.front().parent_path()/inputs.front().stem();if(object_mode)output+=".sho";}
  else if(object_mode&&output.extension()!=".sho"){std::cerr<<"gshai: -ob output must use the .sho extension\n";return 2;}
 }
#ifdef _WIN32
 if(!object_mode&&output.extension().empty())output += ".exe";
#endif
 if(link_mode){
  const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path wrapper=fs::temp_directory_path()/("shay-link-"+std::to_string(stamp)+".cpp");
  {std::ofstream out(wrapper,std::ios::binary);if(!out){std::cerr<<"gshai: cannot write temporary linker entry point\n";return 1;}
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
  if(status!=0){fs::remove(output,ignored);std::cerr<<"gshai: native linker failed\n";return 1;}
  std::cout<<"gshai: linked executable "<<output.string()<<" from "<<inputs.size()<<" .sho object(s)\n";return 0;
 }
 BuildContext context;
 for(const auto&input:inputs)load_file(input,context);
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
   if(!app_file){std::cerr<<"gshai: cannot reopen UI source '"<<input.string()<<"' for rendering\n";return 1;}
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
 if(!write_translation(context,temp,!object_mode,object_mode?object_entry_symbol(output):"shay_program_entry",has_shui,ui_runtime_token,ui_event_bindings,ui_browser_page,pyinit_runtime_header)){std::cerr<<"gshai: cannot write temporary translation unit\n";return 1;}
 const char*configured=std::getenv("CXX");const std::string cxx=configured&&*configured?configured:"c++";
 int status=0;
#ifdef _WIN32
 const std::string compiler_leaf=fs::path(cxx).filename().string();
 const bool use_msvc=compiler_leaf=="cl"||compiler_leaf=="cl.exe";
 std::vector<std::string> arguments;
 if(use_msvc){
  arguments={cxx,"/nologo","/std:c++20","/EHsc",optimization=="0"?"/Od":"/O2","/W0"};
  if(object_mode){arguments.push_back("/c");arguments.push_back(temp.string());arguments.push_back("/Fo:"+output.string());}
  else{arguments.push_back(temp.string());if(has_shui)arguments.push_back("Ws2_32.lib");arguments.push_back("Advapi32.lib");arguments.push_back("/Fe:"+output.string());}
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
 if(status!=0){fs::remove(output,ignored);std::cerr<<"gshai: native compiler/linker failed\n";return 1;}
 for(const auto&artifact:ui_artifacts){
  std::ofstream generated_file(artifact.path,std::ios::binary|std::ios::trunc);
  if(!generated_file){std::cerr<<"gshai: cannot write generated UI file '"<<artifact.path.string()<<"'\n";return 1;}
  generated_file.write(artifact.content.data(),static_cast<std::streamsize>(artifact.content.size()));
  if(!generated_file){std::cerr<<"gshai: failed while writing generated UI file '"<<artifact.path.string()<<"'\n";return 1;}
  if(!object_mode)std::cout<<"gshai: generated UI source "<<artifact.path.string()<<'\n';
 }
 if(!object_mode)std::cout<<"gshai: wrote executable "<<output.string()<<'\n';return 0;
}