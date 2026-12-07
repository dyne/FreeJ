/*  FreeJ
 *  (c) Copyright 2007 Denis Rojo <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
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
 * "$Id: freej.cpp 654 2005-08-18 16:52:47Z jaromil $"
 *
 */

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <config.h>

#ifdef WITH_OGGTHEORA

#include <video_encoder.h>
#include <oggtheora_encoder.h>

DECLARE_CLASS("VideoEncoder", js_vid_enc_class);

////////////////////////////////
// Video Encoder methods
JSFunctionSpec js_vid_enc_methods[] = {
  JS_FN("start_filesave", (js_method<vid_enc_start_filesave, &js_vid_enc_class>), 1, 0),
  JS_FN("stop_filesave", (js_method<vid_enc_stop_filesave, &js_vid_enc_class>), 0, 0),
  JS_FN("start_stream", (js_method<start_stream, &js_vid_enc_class>), 0, 0),
  JS_FN("stop_stream", (js_method<stop_stream, &js_vid_enc_class>), 0, 0),

  JS_FN("add_audio", (js_method<vid_enc_add_audio, &js_vid_enc_class>), 1, 0),
  
  JS_FN("stream_host", (js_method<stream_host, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_port", (js_method<stream_port, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_mountpoint", (js_method<stream_mount, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_title", (js_method<stream_title, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_username", (js_method<stream_username, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_password", (js_method<stream_password, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_homepage", (js_method<stream_homepage, &js_vid_enc_class>), 1, 0),
  JS_FN("stream_description", (js_method<stream_description, &js_vid_enc_class>), 1, 0),

  JS_FS_END
};

JS(js_vid_enc_constructor) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  OggTheoraEncoder *enc;
  enc = new OggTheoraEncoder();
  //  Theora11Encoder *enc;
  //  enc = new Theora11Encoder();

  if(!enc) {
    error("JS::VideoEncoder : error constructing ogg theora video encoder");
    return false;
  }

  if(argc >= 1)

    enc->video_quality = (argv[0]).toInt32();

  if(argc >= 2)

    enc->video_bitrate = (argv[1]).toInt32();

  if(argc >= 3)

    enc->audio_quality = (argv[2]).toInt32();

  if(argc >= 4)

    enc->audio_bitrate = (argv[3]).toInt32();


  // initialization is done with audio

  if(!js_set_private(obj,(void*)enc)) {
    error("JS::VideoEncoder : can't set the private value");
    delete enc; return false;
  }
  if (!js_own_encoder(cx, obj, enc)) {
    js_set_private(obj, nullptr);
    delete enc;
    return false;
  }
  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}

JS(vid_enc_add_audio) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);
  //#ifdef WITH_AUDIO
  //  js_is_instanceOf(&js_audio_jack_class, argv[0]);
  //#endif

  JSObject *jsaudio;

  jsaudio = &(argv[0]).toObject();
  AudioCollector *audio =
    (AudioCollector*) js_private(jsaudio);
  
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  enc->use_audio = true;
  enc->audio = audio;


  return true;
}

JS(vid_enc_start_filesave) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }
  
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;

  if (!VideoEncoder::output_allowed("file recording")) {
    rval.set(JS::BooleanValue(false));
    return true;
  }
  if(!enc->is_running()) enc->start();

  enc->set_filedump(file.c_str());

  return true;
}


JS(vid_enc_stop_filesave) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  enc->set_filedump(NULL);

  return true;
}

JS(start_stream) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  if (!VideoEncoder::output_allowed("streaming")) {
    rval.set(JS::BooleanValue(false));
    return true;
  }

  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }


  act("starting stream to server %s on port %u",shout_get_host(enc->ice),shout_get_port(enc->ice));

  if(!enc->is_running())
    enc->start();
  
  if( shout_open(enc->ice) == SHOUTERR_SUCCESS ) {

    notice("streaming on url: http://%s:%i%s",
	shout_get_host(enc->ice), shout_get_port(enc->ice), shout_get_mount(enc->ice));

    enc->write_to_stream = true;

  } else {

    error("error connecting to server %s: %s",
	  shout_get_host(enc->ice), shout_get_error(enc->ice));

    enc->write_to_stream = false;

  }

  return true;
}

JS(stop_stream) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  enc->write_to_stream = false;

  if(shout_close(enc->ice))
    error("shout_close: %s",shout_get_error(enc->ice));

  //  shout_sync(enc->ice);

  return true;
}

JS(stream_host) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  std::string hostname;
  if (!js_get_string(cx, argv[0], hostname))
    return false;

  if(shout_set_host(enc->ice, hostname.c_str()))
    error("shout_set_host: %s",shout_get_error(enc->ice));

  return true;
}

JS(stream_port) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  JS_PROP_INT(port, argv[0]);

  if(shout_set_port(enc->ice, port))
    error("shout_set_port: %s", shout_get_error(enc->ice));

  return true;
  
}

JS(stream_mount) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  std::string mount;
  if (!js_get_string(cx, argv[0], mount))
    return false;

  if(shout_set_mount(enc->ice, mount.c_str()))
    error("shout_set_mount: %s",shout_get_error(enc->ice));

  return true;

}

JS(stream_title) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }


  JS_CHECK_ARGC(1);
  std::string title;
  if (!js_get_string(cx, argv[0], title))
    return false;

  if(shout_set_name(enc->ice, title.c_str()))
    error("shout_set_title: %s",shout_get_error(enc->ice));

  return true;

}

JS(stream_username) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }


  JS_CHECK_ARGC(1);
  std::string user;
  if (!js_get_string(cx, argv[0], user))
    return false;

  if(shout_set_user(enc->ice, user.c_str()))
    error("shout_set_user: %s",shout_get_error(enc->ice));

  return true;

}

JS(stream_password) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  std::string pass;
  if (!js_get_string(cx, argv[0], pass))
    return false;

  if(shout_set_password(enc->ice, pass.c_str()))
    error("shout_set_pass: %s",shout_get_error(enc->ice));

  return true;

}

JS(stream_homepage) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  std::string url;
  if (!js_get_string(cx, argv[0], url))
    return false;

  if(shout_set_url(enc->ice, url.c_str()))
    error("shout_set_url: %s",shout_get_error(enc->ice));

  return true;

}

JS(stream_description) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  VideoEncoder *enc = (VideoEncoder*)js_private(obj);
  if(!enc) {
    error("%u:%s:%s :: VideoEncoder core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  JS_CHECK_ARGC(1);
  std::string desc;
  if (!js_get_string(cx, argv[0], desc))
    return false;

  if(shout_set_description(enc->ice, desc.c_str()))
    error("shout_set_descrition: %s",shout_get_error(enc->ice));

  return true;

}
  
#endif
