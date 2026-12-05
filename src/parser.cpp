#include "parser.hpp"
#include "useentry.hpp"
#include <filesystem>
#include <cctype>
#include <functional>
#include <unordered_set>
namespace shay {
Parser::Parser(const std::vector<Token> &tokens, std::unordered_set<std::string> active_entries):tokens_(tokens),active_entries_(std::move(active_entries)){}
const Token &Parser::peek() const{return tokens_[current_];}
const Token &Parser::previous() const{return tokens_[current_-1];}
bool Parser::atEnd() const{return peek().kind==TokenKind::End;}
bool Parser::keyword(const Token &token,const std::string &text) const {
 return token.kind==TokenKind::Identifier &&
        (token.text==text || entry_syntax_target(token.text,active_entries_)==text);
}
bool Parser::match(TokenKind kind,const std::string &text){
 if(peek().kind!=kind)return false;
 if(!text.empty() && (kind!=TokenKind::Identifier ? peek().text!=text : !keyword(peek(),text)))return false;
 ++current_;return true;
}
void Parser::skipLine(){while(!atEnd()&&peek().kind!=TokenKind::Newline)++current_;if(peek().kind==TokenKind::Newline)++current_;}
void Parser::error(std::vector<ParseError>&errors,const std::string&message){errors.push_back({peek().line,peek().column,message});}
bool Parser::consume(TokenKind kind,const std::string&text,std::vector<ParseError>&errors,const std::string&message){if(match(kind,text))return true;error(errors,message);return false;}
namespace {
bool numeric_literal(const std::string&value,bool decimal){
 if(value.empty())return false;
 std::size_t at=value.front()=='-'?1:0;
 if(at==value.size())return false;
 bool digit=false,dot=false;
 for(;at<value.size();++at){
  const char ch=value[at];
  if(ch>='0'&&ch<='9'){digit=true;continue;}
  if(decimal&&ch=='.'&&!dot){dot=true;continue;}
  return false;
 }
 return digit&&(!decimal||dot);
}
bool expression_token(const Token&t){
 if(t.kind==TokenKind::Identifier||t.kind==TokenKind::Number)return true;
 return t.kind==TokenKind::Symbol&&(t.text=="+"||t.text=="-"||t.text=="*"||t.text=="/"||t.text=="("||t.text==")");
}
std::string collect_expression(const std::vector<Token>&tokens,std::size_t&at,const std::string&stop,bool&valid){
 std::string result;int depth=0;
 while(at<tokens.size()&&tokens[at].kind!=TokenKind::End&&tokens[at].kind!=TokenKind::Newline){
  const Token&t=tokens[at];
  if(t.kind==TokenKind::Symbol&&depth==0&&(t.text==stop||t.text==")"))break;
  if(!expression_token(t)){valid=false;break;}
  if(t.kind==TokenKind::Symbol&&t.text=="(")++depth;
  if(t.kind==TokenKind::Symbol&&t.text==")"){if(depth==0){valid=false;break;}--depth;}
  result+=t.text;++at;
 }
 if(depth!=0)valid=false;
 return result;
}
}
Program Parser::parse(){
 Program program;
 const auto is_active_entry_definition = [&](const std::string& name) {
  for (const auto& entry : active_entries_)
   if (entry_syntax_pattern(entry, name)) return true;
  return false;
 };
 while(!atEnd()){
  if(match(TokenKind::Newline))continue;
  const auto line=peek().line;Statement statement;statement.line=line;bool valid=true;bool skipCurrentLine=true;
  if(peek().kind==TokenKind::Identifier && is_active_entry_definition(peek().text)){
   statement.kind=StatementKind::DoFunction;
   statement.name=peek().text;
   ++current_;
  }else if(match(TokenKind::Symbol,"!#")){
   statement.kind=StatementKind::MarkFailure;
   valid=consume(TokenKind::Identifier,"",program.errors,"expected a function name after '!#'");
   if(valid)statement.name=previous().text;
  }else if(match(TokenKind::Identifier,"pyblock")){
   statement.kind=StatementKind::PythonBlock;
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after internal Python block marker");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected encoded Python source");
   if(valid)statement.python_code=previous().text;
  }else if(match(TokenKind::Identifier,"timeo")){
   statement.kind=StatementKind::Timeo;
   statement.value=collect_expression(tokens_,current_,"",valid);
   if(statement.value.empty()){error(program.errors,"timeo requires a duration in seconds");valid=false;}
   if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"timeo duration must be a numeric expression");valid=false;}
  }else if(match(TokenKind::Identifier,"runproc")){
   statement.kind=StatementKind::ProcessRun;
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'runproc'");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected a quoted program name");
   if(valid)statement.path=previous().text;
   while(valid&&match(TokenKind::Symbol,",")){
    if(!consume(TokenKind::String,"",program.errors,"process arguments must be quoted strings")){valid=false;break;}
    statement.arguments.push_back(previous().text);
   }
  }else if(match(TokenKind::Identifier,"fileread")||match(TokenKind::Identifier,"filewrite")||match(TokenKind::Identifier,"fileappend")||match(TokenKind::Identifier,"fileexists")||match(TokenKind::Identifier,"filedelete")||match(TokenKind::Identifier,"dircreate")||match(TokenKind::Identifier,"direxists")){
   const std::string operation=previous().text;
   statement.kind=operation=="fileread"?StatementKind::FileRead:(operation=="filewrite"?StatementKind::FileWrite:(operation=="fileappend"?StatementKind::FileAppend:(operation=="fileexists"?StatementKind::FileExists:(operation=="filedelete"?StatementKind::FileDelete:(operation=="dircreate"?StatementKind::DirectoryCreate:StatementKind::DirectoryExists)))));
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after '"+operation+"'");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected a quoted filesystem path");
   if(valid)statement.path=previous().text;
   if(valid&&(statement.kind==StatementKind::FileRead||statement.kind==StatementKind::FileWrite||statement.kind==StatementKind::FileAppend)){
    valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after filesystem path");
    if(valid&&statement.kind==StatementKind::FileRead){
     valid=consume(TokenKind::Identifier,"",program.errors,"expected a variable name to receive file contents");
     if(valid)statement.name=previous().text;
    }else if(valid){
     valid=consume(TokenKind::String,"",program.errors,"expected quoted file contents");
     if(valid)statement.value=previous().text;
    }
   }
  }else if(match(TokenKind::Identifier,"throwit")){
   statement.kind=StatementKind::ThrowError;
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'throwit'");
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected an error category after 'throwit/>'");
   if(valid)statement.error_category=previous().text;
   if(valid)valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after error category");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected a quoted error message");
   if(valid)statement.value=previous().text;
  }else if(match(TokenKind::Identifier,"tryit")){
   statement.kind=StatementKind::TryCatch;
   if(peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after 'tryit'");valid=false;}
   if(peek().kind==TokenKind::Newline)++current_;
   std::vector<Token> tryTokens,catchTokens;bool foundCatch=false,foundEnd=false;int tryDepth=1;
   while(!atEnd()){
    if(keyword(peek(),"tryit")){
     ++tryDepth;(foundCatch?catchTokens:tryTokens).push_back(peek());++current_;continue;
    }
    if(keyword(peek(),"endtry")){
     --tryDepth;
     if(tryDepth==0){foundEnd=true;++current_;if(peek().kind==TokenKind::Newline)++current_;skipCurrentLine=false;break;}
     (foundCatch?catchTokens:tryTokens).push_back(peek());++current_;continue;
    }
    if(tryDepth==1&&!foundCatch&&keyword(peek(),"catchit")){
     foundCatch=true;++current_;
     if(!consume(TokenKind::Identifier,"",program.errors,"expected an error variable name after 'catchit'")){valid=false;break;}
     statement.name=previous().text;
     if(peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after catch variable name");valid=false;}
     if(peek().kind==TokenKind::Newline)++current_;
     continue;
    }
    (foundCatch?catchTokens:tryTokens).push_back(peek());++current_;
   }
   const Token endToken{TokenKind::End,"",peek().line,peek().column};
   tryTokens.push_back(endToken);catchTokens.push_back(endToken);
   if(!foundCatch){error(program.errors,"expected 'catchit' inside tryit block");valid=false;}
   if(!foundEnd){error(program.errors,"expected 'endtry' to close tryit block");valid=false;}
   Parser tryParser(tryTokens,active_entries_);Program tryProgram=tryParser.parse();
   statement.body=std::move(tryProgram.statements);
   for(const auto&e:tryProgram.errors)program.errors.push_back(e);
   if(foundCatch){Parser catchParser(catchTokens,active_entries_);Program catchProgram=catchParser.parse();statement.else_body=std::move(catchProgram.statements);for(const auto&e:catchProgram.errors)program.errors.push_back(e);}
  }else if(match(TokenKind::Identifier,"forlp")){
   statement.kind=StatementKind::ForLoop;
   valid=consume(TokenKind::Symbol,"(",program.errors,"expected '(' after 'forlp'");
   if(valid&&peek().kind==TokenKind::Symbol&&peek().text=="$"&&current_+1<tokens_.size()&&tokens_[current_+1].kind==TokenKind::Identifier&&tokens_[current_+1].text=="execapp"){
    current_+=2;
    statement.is_app_launch=true;
#ifdef _WIN32
    if(!active_entries_.count("wininit")){error(program.errors,"Windows application execution requires '$useentry wininit'");valid=false;}
#else
    if(!active_entries_.count("lininit")){error(program.errors,"Linux application execution requires '$useentry lininit'");valid=false;}
#endif
    while(valid&&!atEnd()&&!(peek().kind==TokenKind::Symbol&&peek().text==";")&&!(peek().kind==TokenKind::Symbol&&peek().text==")")){
     statement.path+=peek().text;++current_;
    }
    if(statement.path.empty()){error(program.errors,"expected an application name after '$execapp'");valid=false;}
    if(valid)valid=consume(TokenKind::Symbol,";",program.errors,"expected ';' after application name");
    if(valid)valid=consume(TokenKind::Identifier,"ifit",program.errors,"expected 'ifit' after application launch");
    while(valid&&!atEnd()&&!(peek().kind==TokenKind::Identifier&&peek().text=="dothis")){
     if(peek().kind==TokenKind::String){
      statement.condition.push_back('"');
      for(char c:peek().text){if(c=='\\'||c=='"')statement.condition.push_back('\\');statement.condition.push_back(c);}
      statement.condition.push_back('"');
     }else statement.condition+=peek().text;
     statement.condition.push_back(' ');++current_;
    }
    if(valid){const auto first=statement.condition.find_first_not_of(" \t\r\n");if(first==std::string::npos)statement.condition.clear();else{const auto last=statement.condition.find_last_not_of(" \t\r\n");statement.condition=statement.condition.substr(first,last-first+1);}}
    if(valid&&statement.condition.empty()){error(program.errors,"ifit requires a condition before dothis");valid=false;}
    if(valid&&statement.condition.rfind("!#",0)==0){
     statement.error_category=statement.condition.substr(2);
     const auto failure_first=statement.error_category.find_first_not_of(" \t\r\n");
     if(failure_first==std::string::npos)statement.error_category.clear();
     else{const auto failure_last=statement.error_category.find_last_not_of(" \t\r\n");statement.error_category=statement.error_category.substr(failure_first,failure_last-failure_first+1);}
     statement.condition="!#"+statement.error_category;
    }
    if(valid)valid=consume(TokenKind::Identifier,"dothis",program.errors,"expected 'dothis' after the ifit condition");
    if(valid)valid=consume(TokenKind::Symbol,"{",program.errors,"expected '{' after 'dothis'");
    std::vector<Token> actionTokens;int braceDepth=1;
    while(valid&&!atEnd()&&braceDepth>0){
     if(peek().kind==TokenKind::Symbol&&peek().text=="{"){++braceDepth;actionTokens.push_back(peek());++current_;continue;}
     if(peek().kind==TokenKind::Symbol&&peek().text=="}"){--braceDepth;if(braceDepth==0){++current_;break;}actionTokens.push_back(peek());++current_;continue;}
     actionTokens.push_back(peek());++current_;
    }
    if(braceDepth!=0){error(program.errors,"expected '}' to close dothis");valid=false;}
    actionTokens.push_back({TokenKind::End,"",peek().line,peek().column});
    Parser actionParser(actionTokens,active_entries_);Program actionProgram=actionParser.parse();
    statement.body=std::move(actionProgram.statements);
    for(const auto&e:actionProgram.errors)program.errors.push_back(e);
    if(valid)valid=consume(TokenKind::Symbol,";",program.errors,"expected ';' before '$doexec'");
    if(valid)valid=consume(TokenKind::Symbol,"$",program.errors,"expected '$doexec' after dothis");
    if(valid)valid=consume(TokenKind::Identifier,"doexec",program.errors,"expected 'doexec'");
    if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected an inpexecdef callback name");
    if(valid)statement.name=previous().text;
    if(valid)valid=consume(TokenKind::Symbol,")",program.errors,"expected ')' after app-execution forlp");
   }else{
   auto collect_header=[&](const std::string& delimiter){
    std::string value;int depth=0;
    while(valid&&!atEnd()&&peek().kind!=TokenKind::Newline){
     if(peek().kind==TokenKind::Symbol&&depth==0&&peek().text==delimiter)break;
     if(peek().kind==TokenKind::Symbol&&peek().text=="(")++depth;
     if(peek().kind==TokenKind::Symbol&&peek().text==")"){if(depth==0)break;--depth;}
     value+=peek().text;++current_;
    }
    return value;
   };
   if(valid)valid=consume(TokenKind::Symbol,"$",program.errors,"forlp initialization must declare its counter with $regint or $regdec");
   if(valid&&match(TokenKind::Identifier,"regint"))statement.type_annotation="integer";
   else if(valid&&match(TokenKind::Identifier,"regdec"))statement.type_annotation="decimal";
   else if(valid){error(program.errors,"forlp counter must use $regint or $regdec");valid=false;}
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a loop counter name");
   if(valid)statement.name=previous().text;
   if(valid)valid=consume(TokenKind::Symbol,"=",program.errors,"expected '=' after loop counter name");
   if(valid)statement.value=collect_header(";");
   if(valid&&statement.value.empty()){error(program.errors,"forlp initialization requires a starting value");valid=false;}
   if(valid)valid=consume(TokenKind::Symbol,";",program.errors,"expected ';' after forlp initialization");
   if(valid)statement.condition=collect_header(";");
   if(valid&&statement.condition.empty()){error(program.errors,"forlp requires a condition");valid=false;}
   if(valid)valid=consume(TokenKind::Symbol,";",program.errors,"expected ';' after forlp condition");
   if(valid)statement.update=collect_header(")");
   if(valid&&statement.update.empty()){error(program.errors,"forlp requires an update operation");valid=false;}
   if(valid){
    const std::string tail=statement.update.rfind(statement.name,0)==0?statement.update.substr(statement.name.size()):std::string();
    if(tail.size()<2||(tail[0]!='+'&&tail[0]!='-'&&tail[0]!='*'&&tail[0]!='/')){
     error(program.errors,"forlp update must be '<counter><operator><value>' using +, -, *, or /");valid=false;
    }
   }
   if(valid)valid=consume(TokenKind::Symbol,")",program.errors,"expected ')' after forlp header");
   if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"expected a newline after forlp header");valid=false;}
   if(peek().kind==TokenKind::Newline)++current_;
   std::vector<Token> bodyTokens;bool foundClose=false;int loopDepth=1;
   while(!atEnd()){
    if(keyword(peek(),"forlp")){++loopDepth;bodyTokens.push_back(peek());++current_;continue;}
    if(keyword(peek(),"clsfor")){
     --loopDepth;
     if(loopDepth==0){foundClose=true;++current_;if(peek().kind==TokenKind::Newline)++current_;skipCurrentLine=false;break;}
     bodyTokens.push_back(peek());++current_;continue;
    }
    bodyTokens.push_back(peek());++current_;
   }
   if(!foundClose){error(program.errors,"expected 'clsfor' to close forlp");valid=false;}
   bodyTokens.push_back({TokenKind::End,"",peek().line,peek().column});
   Parser nested(bodyTokens,active_entries_);Program nestedProgram=nested.parse();
   statement.body=std::move(nestedProgram.statements);
   for(const auto&e:nestedProgram.errors)program.errors.push_back(e);
   }
  }else if(match(TokenKind::Identifier,"ifit")){
   statement.kind=StatementKind::If;
   while(!atEnd()&&peek().kind!=TokenKind::Newline){if(peek().kind==TokenKind::String){const bool direct_right_side=previous().kind==TokenKind::Symbol&&(previous().text=="=="||previous().text=="="||previous().text=="!=");const bool embedded_right_side=current_>=3&&tokens_[current_-1].kind==TokenKind::Symbol&&tokens_[current_-1].text=="["&&tokens_[current_-2].kind==TokenKind::Symbol&&tokens_[current_-2].text=="{"&&tokens_[current_-3].kind==TokenKind::Symbol&&(tokens_[current_-3].text=="=="||tokens_[current_-3].text=="="||tokens_[current_-3].text=="!=");if(!direct_right_side&&!embedded_right_side){error(program.errors,"quoted string values must appear on the right side of ==, =, or !=");valid=false;}statement.condition.push_back('"');for(char c:peek().text){if(c=='\\'||c=='"')statement.condition.push_back('\\');statement.condition.push_back(c);}statement.condition.push_back('"');}else statement.condition+=peek().text;statement.condition.push_back(' ');++current_;}
   if(statement.condition.empty()){error(program.errors,"ifit requires a condition");valid=false;}
   if(peek().kind==TokenKind::Newline)++current_;
   std::vector<Token> bodyTokens,elseTokens;bool foundExec=false,seenElse=false;int ifDepth=1;
   while(!atEnd()){
    if(keyword(peek(),"ifit")){
     ++ifDepth;(seenElse?elseTokens:bodyTokens).push_back(peek());++current_;continue;
    }
    if(keyword(peek(),"exec")){
     --ifDepth;
     if(ifDepth==0){
      foundExec=true;++current_;
      if(peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after 'exec'");valid=false;}
      if(peek().kind==TokenKind::Newline)++current_;
      skipCurrentLine=false;break;
     }
     (seenElse?elseTokens:bodyTokens).push_back(peek());++current_;continue;
    }
    if(ifDepth==1&&keyword(peek(),"elseit")){
     if(seenElse){error(program.errors,"an ifit block can contain only one elseit branch");valid=false;}
     seenElse=true;++current_;
     if(peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after 'elseit'");valid=false;}
     if(peek().kind==TokenKind::Newline)++current_;
     continue;
    }
    (seenElse?elseTokens:bodyTokens).push_back(peek());++current_;
   }
   const Token endToken{TokenKind::End,"",peek().line,peek().column};
   bodyTokens.push_back(endToken);elseTokens.push_back(endToken);
   if(!foundExec){error(program.errors,"expected 'exec' to close the ifit block");valid=false;}
   Parser nested(bodyTokens,active_entries_);Program nestedProgram=nested.parse();
   statement.body=std::move(nestedProgram.statements);
   for(const auto&e:nestedProgram.errors)program.errors.push_back(e);
   if(seenElse){
    Parser elseNested(elseTokens,active_entries_);Program elseProgram=elseNested.parse();
    statement.else_body=std::move(elseProgram.statements);
    for(const auto&e:elseProgram.errors)program.errors.push_back(e);
   }
  }else if(match(TokenKind::Symbol,"$")){
   if(match(TokenKind::Identifier,"doexec")){
    statement.kind=StatementKind::DoFunction;
    valid=consume(TokenKind::Identifier,"",program.errors,"expected an inpexecdef function name after '$doexec'");
    if(valid)statement.name=previous().text;
   }else if(match(TokenKind::Identifier,"regist")){
    if(!active_entries_.count("wininit")){error(program.errors,"\u0027$regist exec\u0027 requires \u0027$useentry wininit\u0027");valid=false;}
    statement.kind=StatementKind::RegistryExec;
    if(valid)valid=consume(TokenKind::Identifier,"exec",program.errors,"expected 'exec' after '$regist'");
    while(valid&&!atEnd()&&peek().kind!=TokenKind::Newline&&!(peek().kind==TokenKind::Symbol&&peek().text==";")){
     statement.path+=peek().text;++current_;
    }
    if(statement.path.empty()){error(program.errors,"expected a .reg file path after '$regist exec'");valid=false;}
   }else if(match(TokenKind::Identifier,"doifhex")){
    if(!active_entries_.count("wininit")){error(program.errors,"'$doifhex' requires '$useentry wininit'");valid=false;}
    statement.kind=StatementKind::RegistryCheck;
    if(valid)valid=consume(TokenKind::Symbol,"[",program.errors,"expected '[' after '$doifhex'");
    while(valid&&!atEnd()&&!(peek().kind==TokenKind::Symbol&&peek().text=="]")){
     std::string value;
     if(peek().kind==TokenKind::Number&&peek().text=="0"&&current_+1<tokens_.size()&&tokens_[current_+1].kind==TokenKind::Identifier&&tokens_[current_+1].text.size()>1&&(tokens_[current_+1].text[0]=='x'||tokens_[current_+1].text[0]=='X')){
      value="0"+tokens_[current_+1].text;++current_;++current_;
     }else if(peek().kind==TokenKind::Identifier&&peek().text.size()>1&&(peek().text[0]=='x'||peek().text[0]=='X')){
      value="0"+peek().text;++current_;
     }else{error(program.errors,"$doifhex accepts hexadecimal DWORD values only");valid=false;break;}
     bool valid_dword=value.size()>=3&&value.size()<=10&&value[0]=='0'&&(value[1]=='x'||value[1]=='X');
     for(std::size_t digit=2;valid_dword&&digit<value.size();++digit)
      valid_dword=std::isxdigit(static_cast<unsigned char>(value[digit]))!=0;
     if(!valid_dword){error(program.errors,"$doifhex values must be 32-bit hexadecimal DWORDs");valid=false;break;}
     statement.hex_values.push_back(value);
     if(statement.hex_values.size()>200){error(program.errors,"$doifhex accepts at most 200 hexadecimal values");valid=false;break;}
    }
    if(valid)valid=consume(TokenKind::Symbol,"]",program.errors,"expected ']' after hexadecimal values");
    if(valid&&statement.hex_values.empty()){error(program.errors,"$doifhex requires at least one hexadecimal value");valid=false;}
   }else if(peek().kind==TokenKind::Identifier&&(peek().text=="regint"||peek().text=="regdec")){
    const std::string numeric_kind=peek().text;++current_;
    statement.kind=StatementKind::Declare;statement.type_annotation=numeric_kind=="regint"?"integer":"decimal";
    valid=consume(TokenKind::Identifier,"",program.errors,"expected a variable name after $"+numeric_kind);
    if(valid)statement.name=previous().text;
    if(valid)valid=consume(TokenKind::Symbol,"=",program.errors,"expected '=' after numeric variable name");
    if(valid)statement.value=collect_expression(tokens_,current_,"",valid);
    if(valid&&statement.value.empty()){error(program.errors,"numeric declarations require an initial value");valid=false;}
    if(valid&&!numeric_literal(statement.value,statement.type_annotation=="decimal")){
     error(program.errors,"type mismatch for '"+statement.name+"': expected "+statement.type_annotation+", got "+(statement.value.find('.')==std::string::npos?"integer":"decimal"));valid=false;
    }
   }else if(peek().kind==TokenKind::Identifier && is_active_entry_definition(peek().text)){
    statement.kind=StatementKind::DoFunction;
    statement.name=peek().text;
    ++current_;
   }else if(match(TokenKind::Identifier,"useentry")){
    statement.kind=StatementKind::UseEntry;
    if(!consume(TokenKind::Identifier,"",program.errors,"expected a lowercase useentry name after '$useentry'")){valid=false;}
    else {
     statement.name=previous().text;
     if(!is_lowercase_useentry_name(statement.name))
      program.errors.push_back({previous().line,previous().column,"unknown or invalid useentry '"+statement.name+"'; names must contain lowercase letters only"});
     if (is_valid_useentry_name(statement.name)) active_entries_.insert(statement.name);
     if(peek().kind!=TokenKind::Newline&&!atEnd()){
      error(program.errors,"unexpected content after '$useentry' name");
      valid=false;
     }
    }
   }else if(match(TokenKind::Identifier,"execapp")){
    statement.kind=StatementKind::ProcessRun;statement.is_app_launch=true;
    if(match(TokenKind::String))statement.path=previous().text;
    else{
     while(peek().kind!=TokenKind::End&&peek().kind!=TokenKind::Newline&&
           !(peek().kind==TokenKind::Symbol&&peek().text==";")){
      statement.path+=peek().text;++current_;
     }
    }
    if(statement.path.empty()){error(program.errors,"expected an application name after '$execapp'");valid=false;}
   }else if(match(TokenKind::Identifier,"shaiiport")||match(TokenKind::Identifier,"shazport")){
    const bool library=previous().text=="shaiiport";statement.kind=library?StatementKind::ImportLibrary:StatementKind::ImportTask;
    const std::string ext=library?".shaii":".shaz";
    std::string filename;
    if(library&&match(TokenKind::String)){
     // Quoted imports are explicit paths on disk; unlike bracket imports,
     // they must not fall back to the siil standard-library search path.
     statement.external_import=true;
     filename=previous().text;
     if(filename.empty()){error(program.errors,"expected an external .shaii filename inside quotes");valid=false;}
     else if(std::filesystem::path(filename).extension()!=ext){error(program.errors,"quoted $shaiiport imports require a .shaii file");valid=false;}
    }else{
     valid=consume(TokenKind::Symbol,"[",program.errors,"expected '[' before the "+ext+" filename");
     while(valid&&!atEnd()&&peek().kind!=TokenKind::Newline&&!(peek().kind==TokenKind::Symbol&&peek().text=="]")){
      if(peek().kind==TokenKind::Identifier||peek().kind==TokenKind::Number||(peek().kind==TokenKind::Symbol&&(peek().text=="."||peek().text=="-"||peek().text=="_"))){filename+=peek().text;++current_;}
      else{error(program.errors,"invalid character in "+ext+" filename");valid=false;}
     }
     if(valid&&filename.empty()){error(program.errors,"expected a "+ext+" filename inside '[' and ']'");valid=false;}
     if(valid)valid=consume(TokenKind::Symbol,"]",program.errors,"expected ']' after the filename");
    }
    if(valid)statement.value=filename;
   }else if(match(TokenKind::Identifier,"logindxfl")){
    statement.kind=StatementKind::LogFileExtension;
    if(match(TokenKind::Symbol,"<")){
     valid=consume(TokenKind::Symbol,".",program.errors,"expected an extension beginning with '.'");
     if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a file extension after '.'");
     if(valid){statement.value="."+previous().text;
      if(statement.value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")!=std::string::npos){error(program.errors,"invalid log file extension");valid=false;}}
     if(valid)valid=consume(TokenKind::Symbol,">",program.errors,"expected '>' after the log file extension");
    }else if(match(TokenKind::Identifier)){
     statement.name=previous().text;statement.dynamic_value=true;
    }else{error(program.errors,"expected '<.extension>' or a variable name after '$logindxfl'");valid=false;}
   }else if(match(TokenKind::Identifier,"logindxnm")){
    statement.kind=StatementKind::LogFileName;
    if(match(TokenKind::String)){
     statement.value=previous().text;
     if(statement.value.empty()){error(program.errors,"log filename cannot be empty");valid=false;}
    }else if(match(TokenKind::Identifier)){
     statement.name=previous().text;statement.dynamic_value=true;
    }else{error(program.errors,"expected a quoted log filename or variable name after '$logindxnm'");valid=false;}
   }else if(match(TokenKind::Identifier,"classfunc")){
    statement.kind=StatementKind::DeclareClass;
    valid=consume(TokenKind::Symbol,"!",program.errors,"expected '!' before the class name");
    if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a class name after '!'");
    if(valid)statement.name="!"+previous().text;
    if(valid&&peek().kind!=TokenKind::Newline){error(program.errors,"expected a newline after class declaration");valid=false;}
    if(peek().kind==TokenKind::Newline)++current_;
    while(match(TokenKind::Newline)){}
    while(valid&&!atEnd()&&!(keyword(peek(),"finish"))){
     if(!consume(TokenKind::Symbol,"$",program.errors,"expected '$declrmthd' or 'finish' inside class")){valid=false;break;}
     if(!consume(TokenKind::Identifier,"declrmthd",program.errors,"expected 'declrmthd' inside class")){valid=false;break;}
     Statement method;method.kind=StatementKind::DeclareMethod;method.line=previous().line;
     if(!consume(TokenKind::Identifier,"",program.errors,"expected a method name after '$declrmthd'")){valid=false;break;}
     method.name=previous().text;
     method.is_empty=match(TokenKind::Identifier,"isemp");
     if(peek().kind!=TokenKind::Newline){error(program.errors,"expected 'isemp' or a newline after method declaration");valid=false;break;}
     ++current_;while(match(TokenKind::Newline)){}
     std::vector<Token> methodTokens;bool foundMethodFinish=false;int methodIfDepth=0;
     while(!atEnd()){
      if(keyword(peek(),"ifit")){++methodIfDepth;methodTokens.push_back(peek());++current_;continue;}
      if(keyword(peek(),"exec")&&methodIfDepth>0){--methodIfDepth;methodTokens.push_back(peek());++current_;continue;}
      if(keyword(peek(),"finish")&&methodIfDepth==0){foundMethodFinish=true;++current_;break;}
      methodTokens.push_back(peek());++current_;
     }
     if(!foundMethodFinish){error(program.errors,"expected 'finish' to close method '"+method.name+"'");valid=false;break;}
     methodTokens.push_back({TokenKind::End,"",peek().line,peek().column});
     Parser methodParser(methodTokens,active_entries_);Program methodProgram=methodParser.parse();
     method.body=std::move(methodProgram.statements);
     std::function<bool(const std::vector<Statement>&)> method_has_return=[&](const auto&items){
      for(const auto&item:items){
       if(item.kind==StatementKind::ReturnValue)return true;
       if(method_has_return(item.body)||method_has_return(item.else_body))return true;
      }
      return false;
     };
     method.has_return=method_has_return(method.body);
     if(method.is_empty&&method.has_return)
      program.errors.push_back({method.line,1,"method '"+method.name+"' is declared isemp but contains 'forw'"});
     for(const auto&e:methodProgram.errors)program.errors.push_back(e);
     statement.body.push_back(std::move(method));
     if(peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after method 'finish'");valid=false;break;}
     if(peek().kind==TokenKind::Newline)++current_;
     while(match(TokenKind::Newline)){}
    }
    if(valid)valid=consume(TokenKind::Identifier,"finish",program.errors,"expected 'finish' to close the class");
    if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after class 'finish'");valid=false;}
   }else if(match(TokenKind::Identifier,"doclass")){
    statement.kind=StatementKind::ExecuteClass;
    valid=consume(TokenKind::Symbol,"!",program.errors,"expected '!' before the class name");
    if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a class name after '!'");
    if(valid)statement.name="!"+previous().text;
   }else if(match(TokenKind::Identifier,"declr")||match(TokenKind::Identifier,"inpexecdef")){
    const bool input_exec_definition=previous().text=="inpexecdef";
    const bool entry_syntax_declaration=previous().text!="declr"&&!input_exec_definition;
    statement.kind=StatementKind::DeclareFunction;
    statement.entry_syntax_declaration=entry_syntax_declaration;
    statement.is_input_exec_definition=input_exec_definition;
    if(valid)valid=consume(TokenKind::Identifier,"",program.errors,entry_syntax_declaration?"expected a function name after entry syntax":"expected a function name after '$declr'");
    if(valid)statement.name=previous().text;
    if(valid)valid=consume(TokenKind::Symbol,"(",program.errors,"expected '(' after function name");
    std::unordered_set<std::string> names;
    while(valid&&peek().kind!=TokenKind::End&&!(peek().kind==TokenKind::Symbol&&peek().text==")")){
     if(!consume(TokenKind::Identifier,"",program.errors,"expected a parameter name")){valid=false;break;}
     const auto parameter=previous().text;
     if(!names.insert(parameter).second){error(program.errors,"duplicate function parameter '"+parameter+"'");valid=false;break;}
     statement.parameters.push_back(parameter);
     if(match(TokenKind::Symbol,","))continue;
     break;
    }
    if(valid)valid=consume(TokenKind::Symbol,")",program.errors,"expected ')' after function parameters");
    if(valid)statement.is_empty=match(TokenKind::Identifier,"isemp");
    if(valid&&input_exec_definition){
     if(peek().kind!=TokenKind::Newline){error(program.errors,"expected a newline before the inpexecdef body");valid=false;}
     if(peek().kind==TokenKind::Newline)++current_;
     while(match(TokenKind::Newline)){}
     if(valid)valid=consume(TokenKind::Symbol,"{",program.errors,"expected '{' to open inpexecdef body");
     std::vector<Token> bodyTokens;bool foundBrace=false;int braceDepth=1;
     while(valid&&!atEnd()){
      if(match(TokenKind::Symbol,"{")){++braceDepth;bodyTokens.push_back(previous());continue;}
      if(match(TokenKind::Symbol,"}")){--braceDepth;if(braceDepth==0){foundBrace=true;break;}bodyTokens.push_back(previous());continue;}
      bodyTokens.push_back(peek());++current_;
     }
     if(!foundBrace){error(program.errors,"expected '}' to close inpexecdef body");valid=false;}
     bodyTokens.push_back({TokenKind::End,"",peek().line,peek().column});
     Parser nested(bodyTokens,active_entries_);Program nestedProgram=nested.parse();
     statement.body=std::move(nestedProgram.statements);
     for(const auto&e:nestedProgram.errors)program.errors.push_back(e);
    }else{
     if(valid&&peek().kind!=TokenKind::Newline){error(program.errors,"expected 'isemp' or a newline after function declaration");valid=false;}
     if(peek().kind==TokenKind::Newline)++current_;
     while(match(TokenKind::Newline)){}
    }
    if(!input_exec_definition){
     if(valid&&match(TokenKind::Identifier,"forw")){
      statement.has_return=true;
      statement.value=collect_expression(tokens_,current_,"",valid);
      if(statement.value.empty()){error(program.errors,"'forw' requires a return expression");valid=false;}
      if(statement.is_empty)
       program.errors.push_back({statement.line,1,"function '"+statement.name+"' is declared isemp but contains 'forw'"});
      if(peek().kind==TokenKind::Newline)++current_;else if(!atEnd()){error(program.errors,"expected a newline after return expression");valid=false;}
      while(match(TokenKind::Newline)){}
      if(valid)valid=consume(TokenKind::Identifier,"finish",program.errors,"expected 'finish' to close the function");
     }else if(valid){
      std::vector<Token> bodyTokens;bool foundFinish=false;int ifDepth=0;
      while(!atEnd()){
       if(keyword(peek(),"ifit")){++ifDepth;bodyTokens.push_back(peek());++current_;continue;}
       if(keyword(peek(),"exec")&&ifDepth>0){--ifDepth;bodyTokens.push_back(peek());++current_;continue;}
       if(keyword(peek(),"finish")&&ifDepth==0){foundFinish=true;++current_;break;}
       bodyTokens.push_back(peek());++current_;
      }
      if(!foundFinish){error(program.errors,"expected 'finish' to close the function");valid=false;}
      bodyTokens.push_back({TokenKind::End,"",peek().line,peek().column});
      Parser nested(bodyTokens);Program nestedProgram=nested.parse();
      statement.body=std::move(nestedProgram.statements);
      std::function<bool(const std::vector<Statement>&)> has_return=[&](const auto&items){
       for(const auto&item:items){
        if(item.kind==StatementKind::ReturnValue)return true;
        if(has_return(item.body)||has_return(item.else_body))return true;
       }
       return false;
      };
      statement.has_return=has_return(statement.body);
      if(statement.is_empty&&statement.has_return)
       program.errors.push_back({statement.line,1,"function '"+statement.name+"' is declared isemp but contains 'forw'"});
      for(const auto&e:nestedProgram.errors)program.errors.push_back(e);
     }
     if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after 'finish'");valid=false;}
     }else if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){error(program.errors,"unexpected token after inpexecdef closing brace");valid=false;}
   }else{error(program.errors,"expected a known directive or an enabled entry syntax after '$'");valid=false;}
  }else if(match(TokenKind::Identifier,"dofunc")||match(TokenKind::Identifier,"doexec")){
   statement.kind=StatementKind::DoFunction;
   valid=consume(TokenKind::Identifier,"",program.errors,"expected a function name after function execution directive");
   if(valid)statement.name=previous().text;
  }else if(match(TokenKind::Identifier,"brew")){
   statement.kind=StatementKind::Declare;
   valid=consume(TokenKind::Identifier,"",program.errors,"expected a variable name after 'brew'");
   if(valid)statement.name=previous().text;
   if(valid&&match(TokenKind::Symbol,":")){
    if(!consume(TokenKind::Identifier,"",program.errors,"expected a type name after ':'"))valid=false;
    else{
     statement.type_annotation=previous().text;
     if(statement.type_annotation!="string"&&statement.type_annotation!="boolean"){
      error(program.errors,"unknown type '"+statement.type_annotation+"'; expected string or boolean");valid=false;
     }
    }
   }
   if(valid)valid=consume(TokenKind::Symbol,"=",program.errors,"expected '=' after variable name or type annotation");
   if(valid&&match(TokenKind::Symbol,"{")){
    statement.map_value=true;
    while(valid&&!(peek().kind==TokenKind::Symbol&&peek().text=="}")&&!atEnd()&&peek().kind!=TokenKind::Newline){
     if(!consume(TokenKind::String,"",program.errors,"map keys must be quoted strings")){valid=false;break;}
     const std::string key=previous().text;
     for(const auto&entry:statement.map_items)if(entry.first==key){error(program.errors,"duplicate map key '"+key+"'");valid=false;break;}
     if(!valid)break;
     if(!consume(TokenKind::Symbol,":",program.errors,"expected ':' after map key")){valid=false;break;}
     std::string value;
     if(match(TokenKind::String))value=previous().text;
     else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))value=previous().text;
     else if(match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))value="-"+previous().text;else{error(program.errors,"expected digits after unary '-' in map value");valid=false;}}
     else{error(program.errors,"map values must be strings, numbers, or booleans");valid=false;}
     if(!valid)break;
     statement.map_items.push_back({key,value});
     if(match(TokenKind::Symbol,","))continue;
     if(!(peek().kind==TokenKind::Symbol&&peek().text=="}")){error(program.errors,"expected ',' or '}' after map entry");valid=false;}
    }
    if(valid)valid=consume(TokenKind::Symbol,"}",program.errors,"expected '}' to close map literal");
   }else if(valid&&match(TokenKind::Identifier,"set")){
    statement.set_value=true;
    if(!consume(TokenKind::Symbol,"[",program.errors,"expected '[' after 'set'"))valid=false;
    while(valid&&!(peek().kind==TokenKind::Symbol&&peek().text=="]")&&!atEnd()&&peek().kind!=TokenKind::Newline){
     std::string item;
     if(match(TokenKind::String))item=previous().text;
     else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))item=previous().text;
     else if(match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))item="-"+previous().text;else{error(program.errors,"expected digits after unary '-' in set");valid=false;break;}}
     else{error(program.errors,"set items must be strings, numbers, or booleans");valid=false;break;}
     statement.list_items.push_back(item);
     if(match(TokenKind::Symbol,","))continue;
     if(!(peek().kind==TokenKind::Symbol&&peek().text=="]")){error(program.errors,"expected ',' or ']' after set item");valid=false;}
    }
    if(valid)valid=consume(TokenKind::Symbol,"]",program.errors,"expected ']' to close set literal");
   }else if(valid&&match(TokenKind::Symbol,"[")){
    statement.list_value=true;
    while(valid&&!(peek().kind==TokenKind::Symbol&&peek().text=="]")&&!atEnd()&&peek().kind!=TokenKind::Newline){
     std::string item;
     if(match(TokenKind::String))item=previous().text;
     else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))item=previous().text;
     else if(match(TokenKind::Symbol,"-")){
      if(match(TokenKind::Number))item="-"+previous().text;
      else{error(program.errors,"expected digits after unary '-' in list");valid=false;break;}
     }else{error(program.errors,"list items must be strings, numbers, or booleans");valid=false;break;}
     statement.list_items.push_back(item);
     if(match(TokenKind::Symbol,","))continue;
     if(!(peek().kind==TokenKind::Symbol&&peek().text=="]")){error(program.errors,"expected ',' or ']' after list item");valid=false;}
    }
    if(valid)valid=consume(TokenKind::Symbol,"]",program.errors,"expected ']' to close list literal");
   }else if(valid){
    if(match(TokenKind::String))statement.value=std::string(1,static_cast<char>(1))+previous().text;
    else if(match(TokenKind::Identifier,"undef"))statement.value=std::string(1,static_cast<char>(2));
    else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))statement.value=previous().text;
    else if(match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))statement.value="-"+previous().text;else{error(program.errors,"expected digits after unary '-'");valid=false;}}
    else{error(program.errors,"expected a string, number, or boolean literal");valid=false;}
   }
   if(valid&&statement.type_annotation.empty()&&!statement.list_value&&!statement.map_value&&!statement.set_value&&!statement.value.empty()&&statement.value.front()!=static_cast<char>(1)&&statement.value.front()!=static_cast<char>(2)&&statement.value!="true"&&statement.value!="false"){
    error(program.errors,"brew cannot declare numeric values; use $regint or $regdec");valid=false;
   }
   if(valid&&!statement.type_annotation.empty()){
    if(statement.list_value||statement.map_value||statement.set_value){error(program.errors,"scalar type annotations cannot be applied to list, map, or set literals");valid=false;}
    else{
     const std::string actual=!statement.value.empty()&&statement.value.front()==static_cast<char>(1)?"string":(!statement.value.empty()&&statement.value.front()==static_cast<char>(2)?"undefined":(statement.value=="true"||statement.value=="false"?"boolean":"number"));
     if(actual!=statement.type_annotation){error(program.errors,"type mismatch for '"+statement.name+"': expected "+statement.type_annotation+", got "+actual);valid=false;}
    }
   }
  }else if(match(TokenKind::Identifier,"inpvarforw")){
   statement.kind=StatementKind::InputVariable;
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'inpvarforw'");
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a variable name after 'inpvarforw/>'");
   if(valid)statement.name=previous().text;
   if(valid&&match(TokenKind::String))statement.value=previous().text;
   if(valid&&peek().kind!=TokenKind::Newline&&!atEnd()){
    error(program.errors,"expected an optional quoted prompt after the input variable name");
    valid=false;
   }
  }else if(match(TokenKind::Identifier,"forw")){
   statement.kind=StatementKind::ReturnValue;
   statement.value=collect_expression(tokens_,current_,"",valid);
   if(statement.value.empty()){error(program.errors,"'forw' requires a return expression");valid=false;}
  }else if(match(TokenKind::Identifier,"logit")){
   statement.kind=StatementKind::LogText;
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'logit'");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected quoted log text after 'logit/>'");
   if(valid)statement.value=previous().text;
  }else if(match(TokenKind::Identifier,"instxt")){
   statement.kind=StatementKind::OutputText;valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'instxt'");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected quoted text after 'instxt/>'");
   if(valid)statement.value=previous().text;
  }else if(match(TokenKind::Identifier,"instxtexit")){
   statement.kind=StatementKind::OutputTextExit;valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'instxtexit'");
   if(valid)valid=consume(TokenKind::String,"",program.errors,"expected quoted text after 'instxtexit/>'");
   if(valid)statement.value=previous().text;
  }else if(match(TokenKind::Identifier,"insval")){
   statement.kind=StatementKind::OutputValue;valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after 'insval'");
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a variable or function name after 'insval/>'");
   if(valid){statement.name=previous().text;statement.output_names.push_back(statement.name);}
   if(valid&&match(TokenKind::Symbol,"[")){
    if(match(TokenKind::String)){statement.output_keyed=true;statement.output_key=previous().text;}
    else if(consume(TokenKind::Number,"",program.errors,"expected a non-negative list index or quoted map key")){
     const std::string index=previous().text;
     if(index.find_first_not_of("0123456789")!=std::string::npos){error(program.errors,"list index must be a non-negative integer");valid=false;}
     else{try{statement.list_index=static_cast<std::size_t>(std::stoull(index));statement.output_indexed=true;}catch(...){error(program.errors,"list index is too large");valid=false;}}
    }else valid=false;
    if(valid)valid=consume(TokenKind::Symbol,"]",program.errors,"expected ']' after collection index");
   }
   if(valid&&match(TokenKind::Symbol,"(")){
    statement.kind=StatementKind::OutputCall;
    statement.output_names.clear();
    if(!(peek().kind==TokenKind::Symbol&&peek().text==")")){
     while(valid){
      auto arg=collect_expression(tokens_,current_,",",valid);
      if(!valid||arg.empty()){error(program.errors,"expected a function argument expression");valid=false;break;}
      statement.arguments.push_back(arg);
      if(match(TokenKind::Symbol,","))continue;
      break;
     }
    }
    if(valid)valid=consume(TokenKind::Symbol,")",program.errors,"expected ')' after function arguments");
   }else if(valid){
    while(match(TokenKind::Symbol,",")){
     if(statement.output_names.size()>=10){
      error(program.errors,"insval/> supports a maximum of 10 variables");
      valid=false;
      skipLine();
      skipCurrentLine=false;
      break;
     }
     if(!consume(TokenKind::Identifier,"",program.errors,"expected a variable name after ','")){
      valid=false;
      break;
     }
     statement.output_names.push_back(previous().text);
    }
   }
  }else if(match(TokenKind::Identifier,"listadd")||match(TokenKind::Identifier,"listset")||match(TokenKind::Identifier,"listremove")){
   const std::string operation=previous().text;
   statement.kind=operation=="listadd"?StatementKind::ListAppend:(operation=="listset"?StatementKind::ListSet:StatementKind::ListRemove);
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after '"+operation+"'");
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a list variable name");
   if(valid)statement.name=previous().text;
   if(valid)valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after the list variable name");
   if(valid&&statement.kind==StatementKind::ListAppend){
    if(match(TokenKind::String))statement.value=previous().text;
    else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))statement.value=previous().text;
    else if(match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))statement.value="-"+previous().text;else{error(program.errors,"expected digits after unary '-'");valid=false;}}
    else{error(program.errors,"listadd value must be a string, number, or boolean literal");valid=false;}
   }else if(valid){
    if(!consume(TokenKind::Number,"",program.errors,"expected a non-negative integer list index"))valid=false;
    else{
     const std::string index=previous().text;
     if(index.find_first_not_of("0123456789")!=std::string::npos){error(program.errors,"list index must be a non-negative integer");valid=false;}
     else{try{statement.list_index=static_cast<std::size_t>(std::stoull(index));}catch(...){error(program.errors,"list index is too large");valid=false;}}
    }
    if(valid&&statement.kind==StatementKind::ListSet){
     valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after list index");
     if(valid&&match(TokenKind::String))statement.value=previous().text;
     else if(valid&&(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false")))statement.value=previous().text;
     else if(valid&&match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))statement.value="-"+previous().text;else{error(program.errors,"expected digits after unary '-'");valid=false;}}
     else if(valid){error(program.errors,"listset value must be a string, number, or boolean literal");valid=false;}
    }
   }
  }else if(match(TokenKind::Identifier,"mapset")||match(TokenKind::Identifier,"mapremove")||match(TokenKind::Identifier,"setadd")||match(TokenKind::Identifier,"setremove")||match(TokenKind::Identifier,"setcontains")){
   const std::string operation=previous().text;
   statement.kind=operation=="mapset"?StatementKind::MapSet:(operation=="mapremove"?StatementKind::MapRemove:(operation=="setadd"?StatementKind::SetAdd:(operation=="setremove"?StatementKind::SetRemove:StatementKind::SetContains)));
   valid=consume(TokenKind::Symbol,"/>",program.errors,"expected '/>' after '"+operation+"'");
   if(valid)valid=consume(TokenKind::Identifier,"",program.errors,"expected a collection variable name");
   if(valid)statement.name=previous().text;
   if(valid)valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after collection variable name");
   if(valid&&(statement.kind==StatementKind::MapSet||statement.kind==StatementKind::MapRemove)){
    valid=consume(TokenKind::String,"",program.errors,"map keys must be quoted strings");
    if(valid)statement.output_key=previous().text;
    if(valid&&statement.kind==StatementKind::MapSet){
     valid=consume(TokenKind::Symbol,",",program.errors,"expected ',' after map key");
     if(valid&&match(TokenKind::String))statement.value=previous().text;
     else if(valid&&(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false")))statement.value=previous().text;
     else if(valid&&match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))statement.value="-"+previous().text;else{error(program.errors,"expected digits after unary '-'");valid=false;}}
     else if(valid){error(program.errors,"mapset value must be a string, number, or boolean literal");valid=false;}
    }
   }else if(valid){
    if(match(TokenKind::String))statement.value=previous().text;
    else if(match(TokenKind::Number)||match(TokenKind::Identifier,"true")||match(TokenKind::Identifier,"false"))statement.value=previous().text;
    else if(match(TokenKind::Symbol,"-")){if(match(TokenKind::Number))statement.value="-"+previous().text;else{error(program.errors,"expected digits after unary '-'");valid=false;}}
    else{error(program.errors,"set operation value must be a string, number, or boolean literal");valid=false;}
   }
  }else{error(program.errors,"unrecognized Shay statement");valid=false;}
  if(skipCurrentLine&&!atEnd()&&peek().kind!=TokenKind::Newline){error(program.errors,"unexpected token after statement");valid=false;}
  if(valid)program.statements.push_back(statement);
  if(skipCurrentLine)skipLine();
 }
 return program;
}
}
