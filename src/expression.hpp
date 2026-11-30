#ifndef SHAY_EXPRESSION_HPP
#define SHAY_EXPRESSION_HPP
#include <cctype>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>
namespace shay {
class NumericExpression {
public:
 NumericExpression(const std::string&source,const std::unordered_map<std::string,double>&values):source_(source),values_(values){}
 bool evaluate(double&result,std::string&error){position_=0;error_.clear();result=expression();skip();if(error_.empty()&&position_!=source_.size())fail("unexpected token in expression");error=error_;return error_.empty();}
private:
 std::string source_;const std::unordered_map<std::string,double>&values_;std::size_t position_=0;std::string error_;
 void skip(){while(position_<source_.size()&&std::isspace(static_cast<unsigned char>(source_[position_])))++position_;}
 bool take(char c){skip();if(position_<source_.size()&&source_[position_]==c){++position_;return true;}return false;}
 void fail(const std::string&m){if(error_.empty())error_=m;}
 double expression(){double v=term();while(error_.empty()){if(take('+'))v+=term();else if(take('-'))v-=term();else break;}return v;}
 double term(){double v=factor();while(error_.empty()){if(take('*'))v*=factor();else if(take('/')){double d=factor();if(d==0){fail("division by zero");return 0;}v/=d;}else break;}return v;}
 double factor(){
  skip();if(take('+'))return factor();if(take('-'))return -factor();
  if(take('(')){double v=expression();if(!take(')'))fail("expected ')' in expression");return v;}
  skip();const std::size_t start=position_;
  if(position_<source_.size()&&(std::isdigit(static_cast<unsigned char>(source_[position_]))||source_[position_]=='.')){
   char*end=nullptr;const char*begin=source_.c_str()+position_;double v=std::strtod(begin,&end);if(end==begin){fail("invalid number");return 0;}position_=static_cast<std::size_t>(end-source_.c_str());return v;
  }
  if(position_<source_.size()&&(std::isalpha(static_cast<unsigned char>(source_[position_]))||source_[position_]=='_')){
   while(position_<source_.size()&&(std::isalnum(static_cast<unsigned char>(source_[position_]))||source_[position_]=='_'))++position_;
   const std::string name=source_.substr(start,position_-start);auto it=values_.find(name);if(it==values_.end()){fail("unknown numeric value '"+name+"'");return 0;}return it->second;
  }
  fail("expected a number, parameter, or parenthesized expression");return 0;
 }
};
namespace detail {
inline std::string trim_condition(const std::string&s){
 const auto first=s.find_first_not_of(" \t\r\n");if(first==std::string::npos)return {};
 const auto last=s.find_last_not_of(" \t\r\n");return s.substr(first,last-first+1);
}
inline bool parse_embedded_text_resource(const std::string&raw,std::string&filename,std::size_t*consumed=nullptr){
 std::size_t i=0;auto skip=[&](){while(i<raw.size()&&std::isspace(static_cast<unsigned char>(raw[i])))++i;};
 skip();if(i>=raw.size()||raw[i++]!='{')return false;skip();
 if(i>=raw.size()||raw[i++]!='[')return false;
 skip();
 if(i>=raw.size()||raw[i++]!='"')return false;
 filename.clear();bool closed=false;
 while(i<raw.size()){
  char c=raw[i++];
  if(c=='"'){closed=true;break;}
  if(c=='\\'&&i<raw.size()){
   char e=raw[i++];
   switch(e){case 'n':filename.push_back('\n');break;case 'r':filename.push_back('\r');break;case 't':filename.push_back('\t');break;default:filename.push_back(e);break;}
  }else filename.push_back(c);
 }
 if(!closed)return false;
 skip();
 if(i>=raw.size()||raw[i++]!=']')return false;
 skip();
 if(i>=raw.size()||raw[i++]!='}')return false;
 if(consumed)*consumed=i;
 return !filename.empty();
}
inline std::vector<std::string> embedded_text_paths(const std::string&source){
 std::vector<std::string> paths;bool quoted=false,escaped=false;
 for(std::size_t i=0;i<source.size();++i){
  if(quoted){if(escaped)escaped=false;else if(source[i]=='\\')escaped=true;else if(source[i]=='"')quoted=false;continue;}
  if(source[i]=='"'){quoted=true;continue;}
  if(source[i]=='{'){std::string name;std::size_t used=0;if(parse_embedded_text_resource(source.substr(i),name,&used)){paths.push_back(name);i+=used-1;}}
 }
 return paths;
}
inline bool embedded_text_contains(const std::string&value,const std::string&contents){
 std::size_t start=0;
 while(start<=contents.size()){
  const auto end=contents.find('\n',start);
  std::string line=contents.substr(start,end==std::string::npos?std::string::npos:end-start);
  if(!line.empty()&&line.back()=='\r')line.pop_back();
  if(!line.empty()&&line==value)return true;
  if(end==std::string::npos)break;
  start=end+1;
 }
 return false;
}
inline bool wraps_condition(const std::string&s){
 if(s.size()<2||s.front()!='('||s.back()!=')')return false;
 int depth=0;for(std::size_t i=0;i<s.size();++i){if(s[i]=='(')++depth;else if(s[i]==')')--depth;if(depth==0&&i+1<s.size())return false;if(depth<0)return false;}return depth==0;
}
inline std::size_t find_logic(const std::string&s,const std::string&word){
 int depth=0;bool quoted=false,escaped=false;
 for(std::size_t i=0;i+word.size()<=s.size();++i){
  if(quoted){if(escaped)escaped=false;else if(s[i]=='\\')escaped=true;else if(s[i]=='"')quoted=false;continue;}
  if(s[i]=='"'){quoted=true;continue;}
  if(s[i]=='('){++depth;continue;}if(s[i]==')'){--depth;continue;}
  if(depth==0&&s.compare(i,word.size(),word)==0){
   const bool left=i==0||std::isspace(static_cast<unsigned char>(s[i-1]));
   const std::size_t end=i+word.size();
   const bool right=end==s.size()||std::isspace(static_cast<unsigned char>(s[end]));
   if(left&&right)return i;
  }
 }
 return std::string::npos;
}
inline std::string expand_logic_rhs(const std::string&left,const std::string&right){
 const std::string rhs=trim_condition(right);
 const std::string ops[]={"==","!=","=",">=","<=",">","<"};
 bool starts_comparison=false;
 for(const auto&op:ops)if(rhs.rfind(op,0)==0){starts_comparison=true;break;}
 if(!starts_comparison)return rhs;
 for(const auto&op:ops){
  int depth=0;bool quoted=false,escaped=false;
  for(std::size_t i=0;i+op.size()<=left.size();++i){
   if(quoted){if(escaped)escaped=false;else if(left[i]=='\\')escaped=true;else if(left[i]=='"')quoted=false;continue;}
   if(left[i]=='"'){quoted=true;continue;}
   if(left[i]=='('){++depth;continue;}if(left[i]==')'){--depth;continue;}
   if(depth==0&&left.compare(i,op.size(),op)==0)
    return trim_condition(left.substr(0,i))+" "+rhs;
  }
 }
 return rhs;
}
inline bool condition(const std::string&raw,const std::unordered_map<std::string,double>&values,const std::unordered_map<std::string,std::string>&strings,const std::unordered_map<std::string,std::string>&resources,bool&result,std::string&error){
 std::string s=trim_condition(raw);
 while(wraps_condition(s))s=trim_condition(s.substr(1,s.size()-2));
 auto pos=find_logic(s,"orit");
 if(pos!=std::string::npos){bool a=false;if(!condition(s.substr(0,pos),values,strings,resources,a,error))return false;if(a){result=true;return true;}bool b=false;if(!condition(expand_logic_rhs(s.substr(0,pos),s.substr(pos+4)),values,strings,resources,b,error))return false;result=b;return true;}
 pos=find_logic(s,"andit");
 if(pos!=std::string::npos){bool a=false;if(!condition(s.substr(0,pos),values,strings,resources,a,error))return false;if(!a){result=false;return true;}bool b=false;if(!condition(expand_logic_rhs(s.substr(0,pos),s.substr(pos+5)),values,strings,resources,b,error))return false;result=b;return true;}
 if(s.rfind("notit ",0)==0){if(!condition(s.substr(6),values,strings,resources,result,error))return false;result=!result;return true;}
 const std::string ops[]={">=","<=","==","!=",">","<","="};
 for(const auto&op:ops){
  int depth=0;bool quoted=false,escaped=false;
  for(std::size_t i=0;i+op.size()<=s.size();++i){
   if(quoted){if(escaped)escaped=false;else if(s[i]=='\\')escaped=true;else if(s[i]=='"')quoted=false;continue;}
   if(s[i]=='"'){quoted=true;continue;}
   if(s[i]=='('){++depth;continue;}if(s[i]==')'){--depth;continue;}
   if(depth==0&&s.compare(i,op.size(),op)==0){
    const std::string lhs=trim_condition(s.substr(0,i));
    const std::string rhs=trim_condition(s.substr(i+op.size()));
    std::string embedded_name;
    if(parse_embedded_text_resource(rhs,embedded_name)){
     auto resource=resources.find(embedded_name);
     if(resource==resources.end()){error="embedded text resource '"+embedded_name+"' was not loaded";return false;}
     if(op!="=="&&op!="="&&op!="!="){error="embedded text comparisons support only ==, =, and !=";return false;}
     if(lhs.empty()||!(std::isalpha(static_cast<unsigned char>(lhs[0]))||lhs[0]=='_')||lhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=std::string::npos){error="left operand of an embedded text comparison must be a variable name";return false;}
     auto found=strings.find(lhs);if(found==strings.end()){error="unknown string value '"+lhs+"'";return false;}
     const bool contains=embedded_text_contains(found->second,resource->second);
     result=op=="!="?!contains:contains;return true;
    }
    if(rhs=="undef"){
      if(op!="=="&&op!="="&&op!="!="){error="undef comparisons support only ==, =, and !=";return false;}
      if(lhs.empty()||!((std::isalpha(static_cast<unsigned char>(lhs[0]))||lhs[0]=='_'))||lhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=std::string::npos){error="left operand of an undef comparison must be a variable name";return false;}
      auto found=strings.find(lhs);if(found==strings.end()){error="unknown string value '"+lhs+"'";return false;}
      const bool is_undef=found->second==std::string(1,static_cast<char>(2));
      result=op=="!="?!is_undef:is_undef;return true;
     }
     if(rhs.size()>=2&&rhs.front()=='"'&&rhs.back()=='"'){
     if(op!="=="&&op!="="&&op!="!="){error="quoted string comparisons support only ==, =, and !=";return false;}
     if(lhs.empty()||!((std::isalpha(static_cast<unsigned char>(lhs[0]))||lhs[0]=='_'))||lhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=std::string::npos){error="left operand of a string comparison must be a variable name";return false;}
     std::string expected;for(std::size_t j=1;j+1<rhs.size();++j){if(rhs[j]=='\\'&&j+2<rhs.size())++j;expected.push_back(rhs[j]);}
     auto found=strings.find(lhs);if(found==strings.end()){error="unknown string value '"+lhs+"'";return false;}
     result=op=="!="?found->second!=expected:found->second==expected;return true;
    }
    double left=0,right=0;NumericExpression a(lhs,values),b(rhs,values);
    if(!a.evaluate(left,error)){error="left operand '"+lhs+"': "+error;return false;}
    if(!b.evaluate(right,error)){error="right operand '"+rhs+"': "+error;return false;}
    if(op==">")result=left>right;else if(op=="<")result=left<right;else if(op==">=")result=left>=right;else if(op=="<=")result=left<=right;else if(op=="=="||op=="=")result=left==right;else result=left!=right;
    return true;
   }
  }
 }
 error="expected a comparison operator (>, <, >=, <=, ==, =, !=)";return false;
}
}
inline bool evaluate_condition(const std::string&condition,const std::unordered_map<std::string,double>&values,bool&result,std::string&error){
 static const std::unordered_map<std::string,std::string> no_strings,no_resources;
 return detail::condition(condition,values,no_strings,no_resources,result,error);
}
inline bool evaluate_condition(const std::string&condition,const std::unordered_map<std::string,double>&values,const std::unordered_map<std::string,std::string>&strings,bool&result,std::string&error){
 static const std::unordered_map<std::string,std::string> no_resources;
 return detail::condition(condition,values,strings,no_resources,result,error);
}
inline bool evaluate_condition(const std::string&condition,const std::unordered_map<std::string,double>&values,const std::unordered_map<std::string,std::string>&strings,const std::unordered_map<std::string,std::string>&resources,bool&result,std::string&error){
 return detail::condition(condition,values,strings,resources,result,error);
}
}
#endif
