#include "json.h"

#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace freej_edit {
Error::Error(std::string c, std::string f, std::string m)
    : code(std::move(c)), field(std::move(f)), message(std::move(m)) {}

const Json &Json::at(const std::string &key) const {
  const auto *object = std::get_if<Object>(&value);
  if (!object || !object->count(key))
    throw Error("invalid_request", "/" + key, "required field is missing");
  return object->at(key);
}
bool Json::has(const std::string &key) const {
  const auto *object = std::get_if<Object>(&value);
  return object && object->count(key);
}

namespace {
std::string quote(const std::string &text) {
  std::ostringstream out;
  out << '"';
  for (unsigned char c : text) {
    switch (c) {
    case '"': out << "\\\""; break;
    case '\\': out << "\\\\"; break;
    case '\b': out << "\\b"; break;
    case '\f': out << "\\f"; break;
    case '\n': out << "\\n"; break;
    case '\r': out << "\\r"; break;
    case '\t': out << "\\t"; break;
    default:
      if (c < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c);
      else out << char(c);
    }
  }
  return out.str() + '"';
}

class Parser {
  const std::string &text;
  std::size_t pos = 0;
  [[noreturn]] void fail() const {
    throw Error("invalid_json", "", "invalid JSON at byte " + std::to_string(pos));
  }
  void space() { while (pos < text.size() && (text[pos]==' ' || text[pos]=='\n' || text[pos]=='\r' || text[pos]=='\t')) ++pos; }
  bool take(char c) { space(); if (pos < text.size() && text[pos]==c) { ++pos; return true; } return false; }
  unsigned hex4() {
    unsigned n = 0;
    for (int i=0; i<4; ++i) {
      if (pos == text.size()) fail();
      char c=text[pos++];
      unsigned v = c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : 16;
      if (v==16) fail();
      n=n*16+v;
    }
    return n;
  }
  void unicode(std::string &s, unsigned c) {
    if (c >= 0xd800 && c <= 0xdbff) {
      if (pos+2 > text.size() || text.substr(pos,2)!="\\u") fail();
      pos+=2;
      unsigned low=hex4();
      if (low<0xdc00 || low>0xdfff) fail();
      c=0x10000+((c-0xd800)<<10)+(low-0xdc00);
    } else if (c>=0xdc00 && c<=0xdfff) fail();
    if (c<0x80) s+=char(c);
    else if (c<0x800) { s+=char(0xc0|(c>>6)); s+=char(0x80|(c&63)); }
    else if (c<0x10000) { s+=char(0xe0|(c>>12)); s+=char(0x80|((c>>6)&63)); s+=char(0x80|(c&63)); }
    else { s+=char(0xf0|(c>>18)); s+=char(0x80|((c>>12)&63)); s+=char(0x80|((c>>6)&63)); s+=char(0x80|(c&63)); }
  }
  std::string string() {
    if (!take('"')) fail();
    std::string s;
    while (pos < text.size()) {
      unsigned char c=text[pos++];
      if (c=='"') return s;
      if (c<32) fail();
      if (c!='\\') {
        s+=char(c);
        if (c>=0x80) {
          unsigned count=c>=0xc2 && c<=0xdf ? 1 : c>=0xe0 && c<=0xef ? 2 : c>=0xf0 && c<=0xf4 ? 3 : 0;
          if (!count) fail();
          unsigned point=c & ((1u<<(6-count))-1);
          for (unsigned i=0;i<count;++i) {
            if (pos==text.size()) fail();
            unsigned char next=text[pos++];
            if ((next&0xc0)!=0x80) fail();
            point=(point<<6)|(next&63); s+=char(next);
          }
          if ((count==1 && point<0x80) || (count==2 && point<0x800) ||
              (count==3 && point<0x10000) || point>0x10ffff || (point>=0xd800 && point<=0xdfff)) fail();
        }
        continue;
      }
      if (pos==text.size()) fail();
      switch(text[pos++]) {
      case '"': s+='"'; break;
      case '\\': s+='\\'; break;
      case '/': s+='/'; break;
      case 'b': s+='\b'; break;
      case 'f': s+='\f'; break;
      case 'n': s+='\n'; break;
      case 'r': s+='\r'; break;
      case 't': s+='\t'; break;
      case 'u': unicode(s,hex4()); break;
      default: fail();
      }
    }
    fail();
  }
  Json read(unsigned depth) {
    if (depth>64) fail();
    space();
    if (pos==text.size()) fail();
    if (text[pos]=='"') return string();
    if (take('{')) {
      Json::Object object;
      if (take('}')) return object;
      do {
        auto key=string();
        if (!take(':') || object.count(key)) fail();
        object.emplace(std::move(key),read(depth+1));
        if (take('}')) return object;
      } while (take(','));
      fail();
    }
    if (take('[')) {
      Json::Array array;
      if (take(']')) return array;
      do {
        array.push_back(read(depth+1));
        if (take(']')) return array;
      } while (take(','));
      fail();
    }
    for (const auto &literal : {std::string("null"),std::string("true"),std::string("false")}) {
      if (text.compare(pos,literal.size(),literal)==0) {
        pos+=literal.size();
        return literal=="null" ? Json() : Json(literal=="true");
      }
    }
    auto begin=pos;
    if (text[pos]=='-') ++pos;
    if (pos==text.size() || text[pos]<'0' || text[pos]>'9') fail();
    if (text[pos]=='0') ++pos;
    else while (pos<text.size() && text[pos]>='0' && text[pos]<='9') ++pos;
    bool integer=true;
    if (pos<text.size() && text[pos]=='.') {
      integer=false; ++pos;
      auto digits=pos;
      while (pos<text.size() && text[pos]>='0' && text[pos]<='9') ++pos;
      if (digits==pos) fail();
    }
    if (pos<text.size() && (text[pos]=='e' || text[pos]=='E')) {
      integer=false; ++pos;
      if (pos<text.size() && (text[pos]=='+' || text[pos]=='-')) ++pos;
      auto digits=pos;
      while (pos<text.size() && text[pos]>='0' && text[pos]<='9') ++pos;
      if (digits==pos) fail();
    }
    if (integer) {
      std::int64_t n;
      auto result=std::from_chars(text.data()+begin,text.data()+pos,n);
      if (result.ec!=std::errc{}) fail();
      return n;
    }
    double n;
    auto result=std::from_chars(text.data()+begin,text.data()+pos,n);
    if (result.ec!=std::errc{} || !std::isfinite(n)) fail();
    return n;
  }
public:
  explicit Parser(const std::string &s) : text(s) {}
  Json parse() { auto result=read(0); space(); if (pos!=text.size()) fail(); return result; }
};
}

Json Json::parse(const std::string &text) { return Parser(text).parse(); }
std::string Json::dump() const {
  if (null()) return "null";
  if (const auto *v=std::get_if<bool>(&value)) return *v ? "true" : "false";
  if (const auto *v=std::get_if<std::int64_t>(&value)) return std::to_string(*v);
  if (const auto *v=std::get_if<double>(&value)) { std::ostringstream s; s<<std::setprecision(17)<<*v; return s.str(); }
  if (const auto *v=std::get_if<std::string>(&value)) return quote(*v);
  std::string s;
  if (const auto *v=std::get_if<Array>(&value)) {
    for (const auto &item:*v) { if (!s.empty()) s+=','; s+=item.dump(); }
    return '['+s+']';
  }
  for (const auto &[key,item]:std::get<Object>(value)) { if (!s.empty()) s+=','; s+=quote(key)+':'+item.dump(); }
  return '{'+s+'}';
}
}
