/*  FreeJ
 *  (c) Copyright 2001-2009 Denis Roio <jaromil@dyne.org>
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

#ifndef __IMPL_LAYERS_H__
#define __IMPL_LAYERS_H__

#include <config.h>

// controllers
#include <kbd_ctrl.h>

/* software layers which don't need special loaders */
#include <generator_layer.h>
#include <geo_layer.h>
#include <image_layer.h> // statically included sdl_image


#ifdef WITH_V4L
#include <v4l2_layer.h>
#endif

#if defined WITH_TEXTLAYER
#include <text_layer.h>
#endif

#ifdef WITH_XSCREENSAVER
#include <xscreensaver_layer.h>
#endif

#ifdef WITH_UNICAP
#include <unicap_layer.h>
#endif

#ifdef WITH_OPENCV
#include <opencv_cam_layer.h>
#endif

#endif
