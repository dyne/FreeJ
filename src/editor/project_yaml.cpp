#include "project_yaml.h"
#include "../../lib/mini-yaml/Yaml.hpp"
#include <string_view>

namespace freej_edit {
namespace {
[[noreturn]] void yaml_error(const std::string &message) {
  throw Error("invalid_yaml","/project",message);
}

bool decimal_digits(std::string_view &text) {
  const auto end=text.find_first_not_of("0123456789");
  if (end==0 || text.empty()) return false;
  text.remove_prefix(end==std::string_view::npos ? text.size() : end);
  return true;
}

bool is_number(std::string_view text) {
  if (text.starts_with('-')) text.remove_prefix(1);
  if (text.starts_with('0')) text.remove_prefix(1);
  else if (!decimal_digits(text)) return false;
  if (text.starts_with('.')) {
    text.remove_prefix(1);
    if (!decimal_digits(text)) return false;
  }
  if (text.starts_with('e') || text.starts_with('E')) {
    text.remove_prefix(1);
    if (text.starts_with('-') || text.starts_with('+')) text.remove_prefix(1);
    if (!decimal_digits(text)) return false;
  }
  return text.empty();
}

Json scalar(const std::string &text) {
  if (text=="{}") return Json::Object{};
  if (text=="[]") return Json::Array{};
  if (text.empty() || text=="~") return nullptr;
  if (text[0]=='"' || text=="true" || text=="false" || text=="null" || is_number(text))
    return Json::parse(text);
  if (text[0]=='{' || text[0]=='[')
    yaml_error("Use indentation for mappings and lists, or {} and [] for empty collections.");
  if (text[0]=='&' || text[0]=='*' || text[0]=='!' || text[0]=='%' || text[0]=='|' || text[0]=='>')
    yaml_error("Expand YAML anchors, aliases and tags. Use a quoted string for multiline text.");
  if (text[0]=='\'') {
    if (text.size()<2 || text.back()!='\'') yaml_error("Unclosed single-quoted string.");
    std::string unquoted;
    for (std::size_t i=1;i<text.size()-1;++i) {
      if (text[i]=='\'' && (++i>=text.size()-1 || text[i]!='\''))
        yaml_error("Use two single quotes for an apostrophe in a single-quoted string.");
      unquoted+=text[i];
    }
    return Json::parse(Json(std::move(unquoted)).dump());
  }
  return Json::parse(Json(text).dump());
}

Json project_value(const Yaml::Node &node) {
  if (node.IsMap()) {
    Json::Object object;
    for (auto it=node.Begin();it!=node.End();it++) {
      const auto entry=*it;
      const auto key=scalar(entry.first);
      const auto *name=std::get_if<std::string>(&key.value);
      if (!name || name->empty() || *name=="<<")
        yaml_error("Use text keys and write out merged values.");
      if (object.contains(*name)) yaml_error("Duplicate key "+key.dump()+".");
      object.emplace(*name,project_value(entry.second));
    }
    return object;
  }
  if (node.IsSequence()) {
    Json::Array array;
    for (auto it=node.Begin();it!=node.End();it++)
      array.push_back(project_value((*it).second));
    return array;
  }
  return node.IsScalar() ? scalar(node.As<std::string>()) : Json();
}

void write_entry(std::string &output,const Json &value,std::size_t indent);

bool plain_key(const std::string &name) {
  if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == 0 ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789-")!=std::string::npos) return false;
  return name!="true" && name!="false" && name!="null" && name!="y" && name!="n" &&
      name!="yes" && name!="no" && name!="on" && name!="off";
}

void write_mapping(std::string &output,const Json::Object &object,std::size_t indent) {
  for (const auto &[name,value]:object) {
    output.append(indent,' ');
    output+=plain_key(name) ? name : Json(name).dump();
    output+=':';
    write_entry(output,value,indent+2);
  }
}

void write_entry(std::string &output,const Json &value,std::size_t indent) {
  if (const auto *object=std::get_if<Json::Object>(&value.value);object && !object->empty()) {
    output+='\n';
    write_mapping(output,*object,indent);
  } else if (const auto *array=std::get_if<Json::Array>(&value.value);array && !array->empty()) {
    output+='\n';
    for (const auto &item:*array) {
      output.append(indent,' ');
      output+='-';
      write_entry(output,item,indent+2);
    }
  } else {
    output+=' ';
    output+=value.dump();
    output+='\n';
  }
}
}

bool is_yaml_project(const std::filesystem::path &path) {
  const auto extension=path.extension();
  return extension==".yaml" || extension==".yml";
}

Json parse_project_yaml(const std::string &text) {
  const auto input=text.starts_with("\xef\xbb\xbf") ? text.substr(3) : text;
  try {
    const auto first=input.find_first_not_of(" \t\r\n");
    // JSON object and array notation is also valid YAML.
    if (first!=std::string::npos && input[first]=='{') return Json::parse(input);
    Yaml::Node yaml;
    Yaml::Parse(yaml,input);
    if (!yaml.IsMap()) yaml_error("Expected a mapping of project fields.");
    return project_value(yaml);
  } catch (const Yaml::Exception &error) {
    yaml_error(error.what());
  } catch (const Error &error) {
    if (error.code!="invalid_json") throw;
    yaml_error("Invalid quoted string, number or UTF-8 text in project YAML.");
  }
}

std::string project_document_text(const std::filesystem::path &path,const Json &document) {
  return editor_report_text(document,!is_yaml_project(path));
}

std::string editor_report_text(const Json &document,bool json) {
  if (json) return document.dump()+"\n";
  std::string output;
  if (const auto *object=std::get_if<Json::Object>(&document.value);object && !object->empty())
    write_mapping(output,*object,0);
  else write_entry(output,document,0);
  return output;
}

}
