#ifndef FREEJ_EDITOR_PLAY_H
#define FREEJ_EDITOR_PLAY_H
#include <chrono>
namespace freej_edit {
int play_command(int argc,char **argv,bool screen_preview=false,
    std::chrono::steady_clock::time_point entered=std::chrono::steady_clock::now());
}
#endif
