/* Test-only synchronous replacement after digest verification, before font open. */
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef FREEJ_TEST_WRAP
extern TTF_Font *__real_TTF_OpenFont(const char *,float);
extern TTF_Font *__real_TTF_OpenFontIO(SDL_IOStream *,bool,float);
#define OPEN_FONT __wrap_TTF_OpenFont
#define OPEN_FONT_IO __wrap_TTF_OpenFontIO
#else
#include <dlfcn.h>
#define OPEN_FONT TTF_OpenFont
#define OPEN_FONT_IO TTF_OpenFontIO
#endif

static void replace_once(const char *entrypoint) {
  static int replaced;
  const char *path=getenv("FREEJ_TEST_FONT_PATH"),*incoming=getenv("FREEJ_TEST_FONT_REPLACEMENT");
  const char *marker=getenv("FREEJ_TEST_FONT_MARKER");
  if(replaced || !path || !incoming || !marker) return;
  if(rename(incoming,path)!=0) abort();
  replaced=1;
  FILE *output=fopen(marker,"w");if(!output) abort();
  if(fprintf(output,"renamed before %s\n",entrypoint)<0 || fclose(output)!=0) abort();
}
TTF_Font *OPEN_FONT(const char *path,float size) {
  replace_once("TTF_OpenFont");
#ifdef FREEJ_TEST_WRAP
  return __real_TTF_OpenFont(path,size);
#else
  TTF_Font *(*real_open)(const char *,float)=dlsym(RTLD_NEXT,"TTF_OpenFont");
  if(!real_open) abort();return real_open(path,size);
#endif
}
TTF_Font *OPEN_FONT_IO(SDL_IOStream *input,bool closeio,float size) {
  replace_once("TTF_OpenFontIO");
#ifdef FREEJ_TEST_WRAP
  return __real_TTF_OpenFontIO(input,closeio,size);
#else
  TTF_Font *(*real_open)(SDL_IOStream *,bool,float)=dlsym(RTLD_NEXT,"TTF_OpenFontIO");
  if(!real_open) abort();return real_open(input,closeio,size);
#endif
}
