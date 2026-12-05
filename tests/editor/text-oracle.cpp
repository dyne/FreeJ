// Independent SDL_ttf fixture raster: deliberately does not link FreeJ helpers.
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <cstdio>
#include <cstdlib>
int main(int argc,char **argv) {
  if(argc!=6 || !TTF_Init()) return 1;
  auto font=TTF_OpenFont(argv[1],std::atoi(argv[2]));if(!font) return 2;
  TTF_SetFontWrapAlignment(font,TTF_HorizontalAlignment(std::atoi(argv[5])));
  auto surface=TTF_RenderText_Blended_Wrapped(font,argv[3],0,SDL_Color{255,255,255,255},std::atoi(argv[4]));
  if(!surface) return 3;
  std::printf("P5\n%d %d\n255\n",surface->w,surface->h);
  for(int y=0;y<surface->h;++y) for(int x=0;x<surface->w;++x) {
    Uint8 r,g,b,a;if(!SDL_ReadSurfacePixel(surface,x,y,&r,&g,&b,&a)) return 4;std::putchar(a);
  }
  SDL_DestroySurface(surface);TTF_CloseFont(font);TTF_Quit();return 0;
}
