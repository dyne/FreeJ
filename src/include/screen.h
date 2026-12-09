/*  FreeJ
 *  (c) Copyright 2001 - 2010 Denis Roio <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

/**
   @file screen.h
   @brief FreeJ generic Screen interface
*/

#ifndef __SCREEN_H__
#define __SCREEN_H__

#include <inttypes.h>
#include <memory>
#include <atomic>
#include <mutex>
#include <vector>
#include <config.h>
#include <SDL3/SDL.h>


#include <closure.h>
#include <linklist.h>
#include <ringbuffer.h>

#include <layer.h>
#include <blitter.h>


template <class T> class Linklist;

///////////////////////
// GLOBAL COLOR MASKING

#if SDL_BYTEORDER == SDL_LIL_ENDIAN
#define red_bitmask   (uint32_t)0x00ff0000
#define rchan         2
#define green_bitmask (uint32_t)0x0000ff00
#define gchan         1
#define blue_bitmask  (uint32_t)0x000000ff
#define bchan         0
#define alpha_bitmask (uint32_t)0xff000000
#define achan         3
#else
// I got much better performance with same bitmasks on my ppc
// maybe runtime detect these like SDL testvidinfo.c?
#define red_bitmask   (uint32_t)0x00ff0000
#define rchan         1
#define green_bitmask (uint32_t)0x0000ff00
#define gchan         2
#define blue_bitmask  (uint32_t)0x000000ff
#define bchan         3
#define alpha_bitmask (uint32_t)0xff000000
#define achan         0
#endif

class PipeWireClient;
class Layer;
class Geometry;
class VideoEncoder;
namespace freej_engine { class FrameStore; struct FrameAccess; }

/**
   This class provides a generic interface common to all different
   output screens present in FreeJ: its methods and properties are
   affecting the visualization of mixed results in output.

   @brief Output screen where results are visualized
*/

class ViewPort : public Entry {
  friend class Layer;
  friend class JsExecutionContext;
 public:
  ViewPort();
  virtual ~ViewPort();

  bool init(int w = 0, int h = 0, int bpp = 0); ///< general initialization

  bool initialized;

  enum fourcc { RGBA32, BGRA32, ARGB32 }; ///< pixel formats understood
  virtual fourcc get_pixel_format() =0; ///< return the pixel format

  virtual void *get_surface() =0; ///< returns direct pointer to video memory

  virtual void *coords(int x, int y) =0;
  ///< returns pointer to pixel (slow! use it once and then move around)

  virtual void blit(Layer *src) =0; ///< operate the blit

  virtual void setup_blits(Layer *lay) =0; ///< setup available blits on added layer

  void blit_layers();
  void blit_layers(bool picture);
  // Script-owned picture samples are presented after ordinary layer composition.
  // Passing an empty sample restores ordinary presentation.
  bool picture_frame(std::vector<uint32_t> pixels, unsigned width, unsigned height,
      const void *owner = nullptr, std::weak_ptr<void> lifetime = {});
  void clear_picture_frame(const void *owner);

  virtual bool add_layer(Layer *lay); ///< add a new layer to the screen
#ifdef WITH_AUDIO
  virtual bool add_audio(PipeWireClient *jcl); ///< connect the sole audio supplier
  bool add_audio(PipeWireClient *jcl, const Layer &source);
  int audio_rate(const Layer &source);
  void write_audio(const Layer &source, const float *samples, std::size_t count,
                   int channels, int rate);
  void flush_audio(const Layer &source);
#endif
  virtual void rem_layer(Layer *lay); ///< remove a layer from the screen
    
  Linklist<Layer> layers; ///< linked list of registered layers

  bool add_encoder(VideoEncoder *enc); ///< add a new encoder for the screen

  Linklist<VideoEncoder> encoders; ///< linked list of registered encoders

#ifdef WITH_GD
  void save_frame(char *file); ///< save a screenshot of the current frame into file
#endif

  void handle_resize();

  virtual void resize(int resize_w, int resize_h);
  virtual void show();
  virtual void clear();

  virtual void fullscreen();
  virtual bool lock() { return(true); };
  virtual bool unlock() { return(true); };

  void reset();

  Geometry geo;

  ringbuffer_t *audio; ///< FIFO ringbuffer for audio

  bool changeres;
  bool resizing;
  int resize_w;
  int resize_h;
  std::atomic<unsigned long> *m_SampleRate; // bound PipeWire sample rate
  

  // opengl special blit
  bool opengl;

  bool indestructible;
 protected:
  virtual bool _init() = 0; ///< implemented initialization

 private:
  friend struct freej_engine::FrameAccess;
  std::unique_ptr<freej_engine::FrameStore> frames_;
  bool capture_active_ = false;
  std::mutex geometry_mutex_;
  std::mutex picture_mutex_;
  std::vector<uint32_t> picture_pixels_;
  bool picture_presented_ = false;
  unsigned picture_width_ = 0, picture_height_ = 0;
  const void *picture_owner_ = nullptr;
  std::weak_ptr<void> picture_lifetime_;
  void stop_encoders();
  void remove_encoder(VideoEncoder *encoder);
#ifdef WITH_AUDIO
  bool bind_audio(PipeWireClient *jcl, const Layer &source, int rate, int channels);
  std::mutex audio_mutex_;
  const Layer *audio_source_ = nullptr;
  int audio_rate_ = 0;
  int audio_channels_ = 0;
#endif

};

#endif
