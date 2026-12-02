/*  FreeJ
 *  (c) Copyright 2009 Andrea Guzzo <xant@dyne.org>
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

#include <CVF0rLayer.h>
#import <CVF0rLayerView.h>
#include <frei0r_freej.h>
#include <jutils.h>

#ifdef WITH_FREI0R
static void get_frei0r_layer_parameter(Layer *lay, Parameter *param, int idx) {
    Freior::get_parameter(static_cast<CVF0rLayer *>(lay)->generator, param, idx);
}
static void set_frei0r_layer_parameter(Layer *lay, Parameter *param, int idx) {
    Freior::set_parameter(static_cast<CVF0rLayer *>(lay)->generator, param, idx);
}
#endif

CVF0rLayer::CVF0rLayer(CVLayerController *controller)
    : CVLayer()
{
    input = controller;
    generator = NULL;
    type = Layer::GL_COCOA;   
    set_name([input name]);
    [input setLayer:this];
}

CVF0rLayer::~CVF0rLayer()
{
    close();
}

void *
CVF0rLayer::feed()
{
    void *res;
	CVPixelBufferRef pixelBuffer;
    if (generator) 
        res = generator->process(fps.get(), NULL);
    if (res) {
        // TODO - handle geometry changes
	    CVReturn err = CVPixelBufferCreateWithBytes (
													 NULL,
													 geo.w,
													 geo.h,
													 k32ARGBPixelFormat,
													 res,
													 geo.w*4,
													 NULL,
													 NULL,
													 NULL,
													 &pixelBuffer
													 );
		if (err == noErr) {
			[(CVF0rLayerController *)input feedFrame:pixelBuffer];
			CVPixelBufferRelease(pixelBuffer);
		}
    }
    return CVLayer::feed();
}

bool CVF0rLayer::open(const char *file) {
#ifdef WITH_FREI0R
    auto *proto = generators ? dynamic_cast<Freior *>(generators->search(file)) : nullptr;
    if(!proto) {
        error("generator not found: %s", file);
        return(false);
    }
    
    close();
    
    generator = Factory<FilterInstance>::new_instance("FilterInstance");
    if (!generator) return false;
    generator->init(proto);

    if (!proto->construct(generator, geo.w, geo.h)) {
        error("freior constructor returned NULL instantiating generator %s", file);
        close();
        return false;
    }
    parameters = &generator->parameters;
    for (auto *param = parameters->begin(); param; param = static_cast<Parameter *>(param->next)) {
        param->layer_set_f = param->filter_set_f ? set_frei0r_layer_parameter : nullptr;
        param->layer_get_f = param->filter_get_f ? get_frei0r_layer_parameter : nullptr;
    }
    
    if (!generator->allocate_output(geo.bytesize)) {
        close();
        return false;
    }
    set_filename(file);
    opened = true;
    return true;
#else
    (void)file;
    return false;
#endif
}

void CVF0rLayer::close() {
    if(generator) {
        parameters = NULL;
        delete generator;
        generator = NULL;
    }
    opened = false;
}

bool CVF0rLayer::_init() {    
    return(true);
}

void CVF0rLayer::register_generators(Linklist<Filter> *gens) {
    generators = gens;
    act("%u registered generators found", gens->len());
}

