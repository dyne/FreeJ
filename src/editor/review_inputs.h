#pragma once

#include "json.h"
#include <filesystem>
#include <map>
#include <memory>

namespace freej_edit {

// Keep the opened inode alive for every reader. The metadata check covers
// the whole interval from opening through verification, including lazy seeks.
class ReviewInput {
public:
  explicit ReviewInput(const std::filesystem::path &path);
  ~ReviewInput();
  ReviewInput(const ReviewInput &)=delete;
  ReviewInput &operator=(const ReviewInput &)=delete;
  const std::filesystem::path &opened_path() const;
  const std::filesystem::path &original_path() const;
  void verify() const;
  std::string digest() const;
  void verify_digest(const std::string &expected) const;
  std::string preview_digest(const std::filesystem::path &canonical_path,std::int64_t duration);
  void verify_index_hit(const std::string &expected) const;

private:
  struct State;
  std::unique_ptr<State> state_;
};

using ReviewInputs=std::map<std::string,std::shared_ptr<const ReviewInput>>;

struct Project;
struct SequenceLayout;
std::string watched_identity(const Project &project,const SequenceLayout &layout);
}
