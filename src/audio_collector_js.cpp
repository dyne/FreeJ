/*  FreeJ
 *  (c) Copyright 2008 Denis Rojo <jaromil@dyne.org>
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
 *
 * $Id $
 *
 */

#include <config.h>
#ifdef WITH_AUDIO
#include <context.h>
#include <jutils.h>

#include <callbacks_js.h>
#include <jsparser.h>
#include <jsparser_data.h>

#include <audio_collector.h>
#include <audio_pipewire.h>

/// Javascript audio collector
JS(js_audio_jack_constructor);
void js_audio_jack_gc(JSContext *cx, JSObject *obj);

DECLARE_CLASS("AudioJack", js_audio_jack_class);
JS(js_audio_jack_get_harmonic);
JS(js_audio_jack_get_harmonics);
JS(js_audio_jack_fft);

JSFunctionSpec js_audio_jack_methods[] = {
  JS_FN("set_layer", (js_method<js_audio_jack_add_layer, &js_audio_jack_class>), 1, 0),
  JS_FN("add_output", (js_method<js_audio_jack_add_output, &js_audio_jack_class>), 1, 0),
  JS_FN("get_harmonic", (js_method<js_audio_jack_get_harmonic, &js_audio_jack_class>), 1, 0),
  JS_FN("get_harmonics", (js_method<js_audio_jack_get_harmonics, &js_audio_jack_class>), 0, 0),
  JS_FN("fft", (js_method<js_audio_jack_fft, &js_audio_jack_class>), 0, 0),
  JS_FS_END
};

JS(js_audio_jack_constructor) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  std::string port;
  
  JS_CHECK_ARGC(3);

  int32_t sample, rate;
  if (!js_get_string(cx, argv[0], port) || !js_get_int(cx, argv[1], sample) ||
      !js_get_int(cx, argv[2], rate))
    return false;
  if (sample <= 0 || rate <= 0)
    JS_ERROR("AudioJack needs a positive FFT window and sample rate");
  
  JsParser *parser = js_get_parser(cx);
  if (!parser)
    return false;
  try {
    auto audio = std::make_shared<AudioCollector>(port.data(), sample, rate);
    if (!js_set_private(obj, audio.get()))
      return false;
    if (!parser->own_audio_collector(cx, audio)) {
      js_set_private(obj, nullptr);
      return false;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}

JS(js_audio_jack_add_output) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  char excp_msg[MAX_ERR_MSG + 1];
  Layer *lay;
  AudioCollector *audio;

  JS_CHECK_ARGC(1);
  //  js_is_instanceOf(&layer_class, argv[0]);

  audio = (AudioCollector*)js_private(obj);
  if(!audio) {
    sprintf(excp_msg, "audio collector core data is NULL");
    goto error;
  }

  lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if(!lay) {
    sprintf(excp_msg, "audio add_output called on an invalid object");
    goto error;
  }

  {
    JsParser *parser = js_get_parser(cx);
    if (!parser)
      return false;
    lay->set_audio_collector(parser->audio_collector(cx, audio));
  }

  return true;

 error:
  JS_ReportErrorUTF8(cx, "can't create %s: %s", __func__, excp_msg);
  return false;
}

JS(js_audio_jack_get_harmonic) {
//  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  char excp_msg[MAX_ERR_MSG + 1];
  float harmonic;

  JS_CHECK_ARGC(1);
  
  JS_PROP_INT(hc, argv[0]);
  
  AudioCollector *audio = (AudioCollector*)js_private(obj);
  if(!audio) {
    sprintf(excp_msg, "audio collector core data is NULL");
    goto error;
  }

  harmonic = audio->GetHarmonic(hc);

  rval.setNumber((double)harmonic);
    return true;
  
 error:
  JS_ReportErrorUTF8(cx, "can't create %s: %s", __func__, excp_msg);
  return false;
}

JS(js_audio_jack_get_harmonics) {
  auto *audio = static_cast<AudioCollector *>(js_private(obj));
  if (!audio) JS_ERROR("Audio core data is NULL");
  JS::RootedObject bands(cx, JS::NewArrayObject(cx, NUM_BARS));
  if (!bands) return false;
  for (int i = 0; i < NUM_BARS; ++i) {
    JS::RootedValue value(cx, JS::DoubleValue(audio->GetHarmonic(i)));
    if (!JS_SetElement(cx, bands, i, value)) return false;
  }
  rval.setObject(*bands);
  return true;
}

JS(js_audio_jack_add_layer) {
   func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

   Layer *lay;
   rval.set(JS::BooleanValue(false));

   if(argc<1) JS_ERROR("missing argument");
   //   js_is_instanceOf(&layer_class, argv[0]);
   
   lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
   if(!lay) JS_ERROR("Layer core data is NULL");

   if(!lay->screen) {
     error("layer %s is not added to any screen", lay->name);
     rval.set(JS::BooleanValue(false));
     return true;
   }
   
   AudioCollector *audio = (AudioCollector*)js_private(obj);
   if(!audio) JS_ERROR("Audio core data is NULL");
   if(!audio->IsConnected()) {
     error("audio input is not attached to PipeWire");
     rval.set(JS::BooleanValue(false));
     return true;
   }

   rval.set(JS::BooleanValue(lay->screen->add_audio(audio->Device, *lay)));

   return true;
}

JS(js_audio_jack_fft) {
//  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  char excp_msg[MAX_ERR_MSG + 1];

  AudioCollector *audio = (AudioCollector*)js_private(obj);
  if(!audio) {
    sprintf(excp_msg, "audio collector core data is NULL");
    goto error;
  }
  
  audio->GetFFT();

  return true;

 error:
  JS_ReportErrorUTF8(cx, "can't create %s: %s", __func__, excp_msg);
  return false;
}

void js_audio_jack_gc(JSContext *cx, JSObject *obj) {
  func("%s",__PRETTY_FUNCTION__);

  AudioCollector *audio = (AudioCollector*)js_private(obj);
  if(!audio) return;

  delete audio;

}
  
#endif
