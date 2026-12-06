#include "caption_glossary.h"
#include "project.h"
#include <algorithm>
#include <string_view>

namespace freej_edit {
namespace {
constexpr std::size_t max_phrase_words=8;
constexpr std::size_t max_phrase_bytes=80;
constexpr std::size_t max_rules=32;
constexpr std::size_t max_variants=32;
constexpr std::size_t max_caption_bytes=16384;

[[noreturn]] void bad(const std::string &field,const std::string &message) {
  throw Error("invalid_request",field,message);
}

bool ascii_alphanumeric(unsigned char c) {
  return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9');
}

bool word_byte(unsigned char c) {
  // Keep non-ASCII characters and underscores attached to their word.
  return ascii_alphanumeric(c) || c=='_' || c>=0x80;
}

bool phrase_separator(std::string_view text) {
  const auto content=text.find_first_not_of(" \t");
  return !text.empty() && (content==text.npos ||
      (text[content]=='-' && text.find_first_not_of(" \t",content+1)==text.npos));
}

struct Word {
  std::size_t begin,end;
  std::string folded;
};

std::vector<Word> words(std::string_view text) {
  std::vector<Word> found;
  for (std::size_t at=0;at<text.size();) {
    if (!word_byte(text[at])) { ++at; continue; }
    const auto begin=at;
    while (at<text.size() && word_byte(text[at])) ++at;
    std::string folded(text.substr(begin,at-begin));
    for (char &c:folded) if (c>='A' && c<='Z') c=char(c-'A'+'a');
    found.push_back({begin,at,std::move(folded)});
  }
  return found;
}

const std::string &phrase_string(const Json &value,const std::string &field) {
  const auto *text=std::get_if<std::string>(&value.value);
  if (!text || text->empty() || text->size()>max_phrase_bytes)
    bad(field,"expected a phrase of 1..80 ASCII bytes");
  return *text;
}

CaptionGlossary::key_type phrase_key(const std::string &text,const std::string &field) {
  const auto tokens=words(text);
  if (tokens.empty() || tokens.size()>max_phrase_words || tokens.front().begin!=0 || tokens.back().end!=text.size())
    bad(field,"expected 1..8 ASCII words separated by spaces or a single hyphen");
  CaptionGlossary::key_type key;
  std::size_t previous_end=0;
  for (const auto &token:tokens) {
    if (!std::all_of(token.folded.begin(),token.folded.end(),ascii_alphanumeric) ||
        (previous_end!=0 && !phrase_separator(std::string_view(text).substr(previous_end,token.begin-previous_end))))
      bad(field,"expected 1..8 ASCII words separated by spaces or a single hyphen");
    key.push_back(token.folded);
    previous_end=token.end;
  }
  if (text.find('\t')!=std::string::npos)
    bad(field,"use spaces or hyphens in glossary phrases");
  return key;
}

std::string correct_caption(const CaptionGlossary &glossary,std::string_view before) {
  const auto tokens=words(before);
  std::string corrected;
  std::size_t copied=0;
  CaptionGlossary::key_type key;
  key.reserve(max_phrase_words);
  for (std::size_t start=0;start<tokens.size();) {
    key.clear();
    const std::string *replacement=nullptr;
    std::size_t next=start+1;
    for (std::size_t end=start;end<tokens.size() && end-start<max_phrase_words;++end) {
      if (end>start && !phrase_separator(before.substr(tokens[end-1].end,tokens[end].begin-tokens[end-1].end))) break;
      key.push_back(tokens[end].folded);
      if (const auto found=glossary.find(key);found!=glossary.end()) {
        replacement=&found->second;
        next=end+1;
      }
    }
    if (replacement) {
      corrected.append(before.substr(copied,tokens[start].begin-copied));
      corrected.append(*replacement);
      copied=tokens[next-1].end;
    }
    start=next;
  }
  corrected.append(before.substr(copied));
  return corrected;
}
}

CaptionGlossary load_caption_glossary(const Json &value) {
  const std::string root="/caption_glossary";
  const auto *rules=std::get_if<Json::Array>(&value.value);
  if (!rules || rules->size()>max_rules) bad(root,"expected at most 32 glossary rules");
  CaptionGlossary glossary;
  for (std::size_t i=0;i<rules->size();++i) {
    const auto field=root+"/"+std::to_string(i);
    const auto &rule=(*rules)[i];
    const auto *object=std::get_if<Json::Object>(&rule.value);
    if (!object || object->size()!=2 || !rule.has("replacement") || !rule.has("variants"))
      bad(field,"expected replacement and variants");
    const auto &replacement=phrase_string(rule.at("replacement"),field+"/replacement");
    const auto add=[&](const std::string &phrase,const std::string &path) {
      auto key=phrase_key(phrase,path);
      auto [existing,inserted]=glossary.emplace(std::move(key),replacement);
      if (!inserted && existing->second!=replacement)
        bad(path,"phrase matches more than one replacement");
    };
    add(replacement,field+"/replacement");
    const auto *variants=std::get_if<Json::Array>(&rule.at("variants").value);
    if (!variants || variants->empty() || variants->size()>max_variants)
      bad(field+"/variants","expected 1..32 variant phrases");
    for (std::size_t n=0;n<variants->size();++n) {
      const auto variant_field=field+"/variants/"+std::to_string(n);
      add(phrase_string((*variants)[n],variant_field),variant_field);
    }
  }
  return glossary;
}

Json suggest_captions(const Project &project,const std::string &attachment_id) {
  if (!project.sequence) throw Error("unavailable_capability","/project","caption suggestions require a version-2 sequence");
  const auto attachment=std::find_if(project.subtitles.begin(),project.subtitles.end(),[&](const auto &entry) {
    return entry.id==attachment_id;
  });
  if (attachment==project.subtitles.end()) bad("/attachment","unknown subtitle attachment; inspect with edit validate");
  Json::Array suggestions;
  if (!project.caption_glossary.empty()) for (const auto &cue:attachment->srt.cues) {
    const auto edit=attachment->caption_overrides.find(cue.id);
    const bool hidden=edit!=attachment->caption_overrides.end() && edit->second.hidden;
    const auto &before=edit!=attachment->caption_overrides.end() && edit->second.text ? *edit->second.text : cue.text;
    auto after=correct_caption(project.caption_glossary,before);
    if (after==before) continue;
    if (after.size()>max_caption_bytes)
      throw Error("text_overflow","/caption_glossary","correction for "+cue.id+" exceeds 16384 UTF-8 bytes");
    suggestions.emplace_back(Json::Object{{"cue",cue.json()},{"before",before},{"after",after},
        {"operation",Json::Object{{"op","set_caption"},{"attachment",attachment->id},{"sha256",attachment->srt.digest},
          {"cue",cue.id},{"text",std::move(after)},{"hidden",hidden}}}});
  }
  return Json::Object{{"ok",true},{"command","suggest-captions"},{"dry_run",true},
      {"expected_revision",project.document.at("revision")},{"attachment",attachment->id},
      {"sha256",attachment->srt.digest},{"suggestions",std::move(suggestions)}};
}
}
