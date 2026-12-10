/*  FreeJ
 *  (c) Copyright 2009-2010 Denis Roio <jaromil@dyne.org>
 *
 * This source code  is free software; you can  redistribute it and/or
 * modify it under the terms of the GNU Public License as published by
 * the Free Software  Foundation; either version 3 of  the License, or
 * (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but  WITHOUT ANY  WARRANTY; without  even the  implied  warranty of
 * MERCHANTABILITY or FITNESS FOR  A PARTICULAR PURPOSE.  Please refer
 * to the GNU Public License for more details.
 *
 * You should  have received  a copy of  the GNU Public  License along
 * with this source code; if  not, write to: Free Software Foundation,
 * Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#ifndef __FREEJ_CAIRO_H__
#define __FREEJ_CAIRO_H__

#include <config.h>
#ifdef WITH_CAIRO

#include <color.h>
#include <geo_path.h>
#include <layer.h>

#include <cairo.h>
#include <jsapi.h>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class VectorPainter;
class VectorEffectGroup;

class CairoColor: public Color {

 public:
  CairoColor(cairo_t *cai);
  ~CairoColor();

 protected:
  void set();

 private:
  cairo_t *cairo;

};

class CairoLayer: public Layer {

 public:
  CairoLayer();
  ~CairoLayer();

  bool open(const char *file);
  void *feed();
  void copy_rgba(std::uint8_t *output, bool premultiplied);
  void close();

  cairo_t *cairo;

  Color *color;
  Color *saved_color;

  bool set_color(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv, int idx);

  ///////////////////////////////////////////////
  // public methods exported to language bindings

  // Cairo API
  void save();
  void restore();
  void new_path();
  void close_path();
  void fill();
  void stroke();
  bool stroke_path(const GeoPath &path, double progress, GeoPath::Point offset,
                   std::optional<uint32_t> ink);
  bool clear(std::optional<uint32_t> ink);
  std::unique_ptr<VectorPainter> begin_drawing(bool clear_first, bool inherit_style = true);
  VectorEffectGroup &effect_group();
  bool publish_drawing(const VectorPainter &drawing);
  bool circle_fill(double x, double y, double radius, std::optional<uint32_t> ink);
  void scale(double xx, double yy);
  void rotate(double angle);
  void translate(int xx, int yy);
  void line_to(double xx, double yy);
  void move_to(double xx, double yy);
  void curve_to(int x1, int y1, int x2, int y2, int x3, int y3);
  void rect(double x1, double y1, double x2, double y2);
  void arc(double xc, double yc, double radius, double angle1, double angle2);
  void set_line_width(double wid);
  int get_line_width();

  // Mozilla's GFX compatibility API
  void quad_curve_to(double x1, double y1, double x2, double y2);
  void fill_rect(double x1, double y1, double x2, double y2);

  // Color facilities
  void push_color();
  void pop_color();

 protected:
  bool _init();

 private:
  cairo_surface_t *surf;
  cairo_surface_t *scratch_ = nullptr;
  std::unique_ptr<VectorEffectGroup> effect_group_;
  std::mutex drawing_mutex_;
  std::vector<uint32_t> snapshot_;
  
   // allow to use Factory on this class
  FACTORY_ALLOWED
};

#endif
#endif
