#include "editor/play_progress.h"
#include "engine/composition_tick.h"
#include <iostream>
#include <poll.h>
#include <unistd.h>

using namespace freej_engine;
namespace {
void notify(int fd,const std::string &message) {
  const auto line=message+"\n";
  if (::write(fd,line.data(),line.size())!=ssize_t(line.size())) throw std::runtime_error("notify pipe failed");
}
char command(int fd) {
  pollfd input{fd,POLLIN,0};
  if (::poll(&input,1,8000)!=1) throw std::runtime_error("controlled gate safety deadline");
  char value;
  if (::read(fd,&value,1)!=1) throw std::runtime_error("controlled gate closed");
  return value;
}
struct Source final : CompositionSource {
  int index,input,output;
  Source(int index,int input,int output):index(index),input(input),output(output) {}
  SourceSnapshot resolve(const CompositionRequest &r) override { return {r.frame,r.begin,{}}; }
  FrameLease prepare(const CompositionRequest &,const SourceSnapshot &) override {
    throw std::runtime_error("missing preparation contract");
  }
  FrameLease prepare(const CompositionRequest &,const SourceSnapshot &,const Preparation &p) override {
    WorkObserver::Phase progress("controlled decode "+std::to_string(index),
        "worker-"+std::to_string(index)+".mov",index+2);
    progress.work("frames",std::nullopt);
    std::uint64_t count=0;
    notify(output,std::to_string(index)+"E");
    // Deliberately opaque to the cooperative checkpoint. A separate observer
    // must keep reporting while the actual calling/worker thread is occupied.
    for (;;) {
      const auto value=command(input);
      if (value=='r') break;
      if (value=='f') { notify(output,std::to_string(index)+"F"); throw std::runtime_error("injected opaque failure"); }
      if (value=='a') { progress.update(++count); notify(output,std::to_string(index)+"A"+std::to_string(count)); }
      else if (value=='p') {
        progress.update(count);
        { WorkObserver::Phase poll("polling source "+std::to_string(index)); }
        notify(output,std::to_string(index)+"P");
      } else throw std::runtime_error("unknown controlled command");
    }
    notify(output,std::to_string(index)+"R");
    p.checkpoint();
    auto result=std::make_shared<Frame>(); result->layout={1,1,4,FrameFormat::rgba32};
    result->pixels={0xff000001u+unsigned(index)};
    return result;
  }
};
}
int main(int argc,char **argv) {
  if (argc!=5) return 2;
  try {
    const unsigned workers=std::stoul(argv[1]);
    const int first=std::stoi(argv[2]),second=std::stoi(argv[3]),output=std::stoi(argv[4]);
    freej_edit::PlayProgress progress("controlled preparation");
    CompositionOptions options; options.workers=workers; options.timeout=std::chrono::seconds(12);
    std::vector<std::shared_ptr<CompositionSource>> sources{std::make_shared<Source>(0,first,output)};
    std::vector<std::size_t> indices{0};
    if (workers==2) { sources.push_back(std::make_shared<Source>(1,second,output)); indices.push_back(1); }
    CompositionClock clock(sources,{{1,1,indices}},options);
    auto result=clock.evaluate({7,9,0,0,0,Rational(),Rational(1,25)});
    if (result->views[0]->pixels[0]!=(workers==2 ? 0xff000002u : 0xff000001u))
      throw std::runtime_error("pixel oracle differs");
    progress.presented(); notify(output,"PRESENTED");
    if (command(first)!='q') throw std::runtime_error("missing final release");
    std::cout<<"{\"ok\":true,\"workers\":"<<workers<<"}\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr<<"controlled error: "<<error.what()<<'\n';
    return 3;
  }
}
