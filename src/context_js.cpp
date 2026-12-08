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
 *
 */

#include "script_thread.h"
#include "editor/title_design.h"
#include <js/JSON.h>
#include <dirent.h>
#include <cmath>

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <jsparser.h>
#include <video_encoder.h>
#include <controller.h>
//#include <fps.h>

// global environment class
JSClass global_class = {"Freej", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

JSFunctionSpec global_functions[] = {
    /*    name          native			nargs    */
    JS_FN("cafudda", js_method<cafudda>, 1, 0),
    JS_FN("run", js_method<cafudda>, 1, 0),
    JS_FN("quit", js_method<quit>, 0, 0),
    JS_FN("add_screen", js_method<add_screen>, 1, 0),
    JS_FN("rem_screen", js_method<rem_screen>, 1, 0),
    JS_FN("add_layer", js_method<ctx_add_layer>, 1, 0),
    //    JS_FN("selected_layer", js_method<selected_screen>, 0, 0),
    JS_FN("debug", js_method<debug>, 1, 0),
    JS_FN("set_debug", js_method<js_set_debug>, 0, 0),
    JS_FN("rand", js_method<rand>, 0, 0),
    JS_FN("srand", js_method<srand>, 1, 0),
    JS_FN("pause", js_method<pause>, 0, 0),
    JS_FN("fullscreen", js_method<fullscreen>, 0, 0),
    JS_FN("set_clear_all", js_method<set_clear_all>, 0, 0),
    JS_FN("unset_clear_all", js_method<unset_clear_all>, 0, 0),
    JS_FN("set_fps", js_method<set_fps>, 1, 0),
    JS_FN("get_width", js_method<get_width>, 0, 0),
    JS_FN("get_height", js_method<get_height>, 0, 0),
    JS_FN("set_resolution", js_method<set_resolution>, 2, 0),
    JS_FN("scandir", js_method<freej_scandir>, 1, 0),
    JS_FN("echo", js_method<freej_echo>, 1, 0),
    JS_FN("echo_func", js_method<freej_echo_func>, 1, 0),
    JS_FN("strstr", js_method<freej_strstr>, 2, 0),
    //    JS_FN("stream_start", js_method<stream_start>, 0, 0),
    //    JS_FN("stream_stop", js_method<stream_stop>, 0, 0),
    JS_FN("measure_layout", js_method<measure_layout>, 1, 0),
    JS_FN("resolve_title_style", js_method<resolve_title_style>, 3, 0),
    JS_FN("read_file", js_method<read_file>, 1, 0),
    JS_FN("file_to_strings", js_method<file_to_strings>, 1, 0),
    JS_FN("register_controller", js_method<register_controller>, 1, 0),
    JS_FN("rem_controller", js_method<rem_controller>, 1, 0),
    JS_FN("register_encoder", js_method<register_encoder>, 1, 0),
    JS_FN("include", js_method<include_javascript_file>, 1, 0),
    JS_FN("open_show", js_method<open_show_js>, 1, 0),
    JS_FN("show_id", js_method<show_id_js>, 0, 0),
    JS_FN("unload_show", js_method<unload_show_js>, 1, 0),
    JS_FN("use", js_method<execute_javascript_command>, 1, 0),
    JS_FN("exec", js_method<system_exec>, 1, 0),
    JS_FN("list_filters", js_method<list_filters>, 0, 0),
    JS_FN("picture_catalog", js_method<picture_catalog>, 0, 0),
    JS_FN("picture_create", js_method<picture_create>, 3, 0),
    JS_FN("picture_sample", js_method<picture_sample>, 3, 0),
    JS_FN("picture_update", js_method<picture_update>, 2, 0),
    JS_FN("picture_clear", js_method<picture_clear>, 1, 0),
    JS_FN("gc", js_method<js_gc>, 0, 0),
    JS_FN("reset", js_method<reset_js>, 0, 0),
    JS_FS_END
};

JS(js_gc) {
	//JS_GC(cx);
	return true;
    //    env->js->gc();
}

JS(cafudda) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  double seconds = 0;
  if (argc && !js_get_double(cx, argv[0], seconds))
    return false;
  owner->cafudda(seconds);
  return true;
}

JS(pause) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  owner->pause = !owner->pause;
  return true;
}

JS(quit) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  owner->quit = true;
  return true;
}


JS(rem_screen) {
  JS_CHECK_ARGC(1);
  auto *screen = static_cast<ViewPort *>(js_get_native(cx, argv[0], &screen_class));
  if (!screen)
    JS_ERROR("argument is not an initialized Screen");
  warning("Context::rem_screen TODO");
  return true;
}

JS(add_screen) {
  JS_CHECK_ARGC(1);
  auto *screen = static_cast<ViewPort *>(js_get_native(cx, argv[0], &screen_class));
  if (!screen)
    JS_ERROR("argument is not an initialized Screen");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(owner->add_screen(screen)));
  return true;
}

JS(ctx_add_layer) {
  JS_CHECK_ARGC(1);
  auto *layer = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if (!layer)
    JS_ERROR("argument is not a Layer");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(owner->add_layer(layer)));
  return true;
}

JS(list_filters) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  JS::RootedObject array(cx, JS::NewArrayObject(cx, 0));
  if (!array)
    return false;
  int i = 0;
  for (auto *filter = owner->filters.begin(); filter; filter = static_cast<Filter *>(filter->next)) {
    JSString *name = js_new_utf8_string(cx, filter->name, strlen(filter->name));
    if (!name)
      return false;
    JS::RootedValue value(cx, JS::StringValue(name));
    if (!JS_SetElement(cx, array, i++, value))
      return false;
  }
  rval.set(JS::ObjectOrNullValue(array));
  return true;
}

JS(register_controller) {
  JS_CHECK_ARGC(1);
  auto *controller = static_cast<Controller *>(js_get_native(cx, argv[0], &js_ctrl_class));
  if (!controller)
    JS_ERROR("argument is not a Controller");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(owner->register_controller(controller)));
  return true;
}

JS(rem_controller) {
  JS_CHECK_ARGC(1);
  auto *controller = static_cast<Controller *>(js_get_native(cx, argv[0], &js_ctrl_class));
  if (!controller)
    JS_ERROR("argument is not a Controller");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(owner->rem_controller(controller)));
  return true;
}

#ifdef WITH_OGGTHEORA
JS(register_encoder) {
  JS_CHECK_ARGC(1);
  auto *encoder = static_cast<VideoEncoder *>(js_get_native(cx, argv[0], &js_vid_enc_class));
  if (!encoder)
    JS_ERROR("argument is not a VideoEncoder");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(owner->add_encoder(encoder)));
  return true;
}
#endif

JS(fullscreen) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  auto *screen = owner->screens.selected();
  if (!screen)
    JS_ERROR("no screen registered");
  script_thread::on_host([&] { screen->fullscreen(); });
  return true;
}

JS(set_clear_all) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  owner->clear_all = true;
  return true;
}

JS(unset_clear_all) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  owner->clear_all = false;
  return true;
}

JS(set_fps) {
  if (argc < 1) {
    JS_ReportErrorUTF8(cx, "set_fps requires a rate");
    return false;
  }
  Context *owner = js_get_owner(cx);
  int32_t fps;
  if (!owner || !js_get_int(cx, argv[0], fps))
    return false;
  if (fps <= 0) {
    JS_ReportErrorUTF8(cx, "set_fps requires a positive rate");
    return false;
  }
  owner->fps.set(fps);
  return true;
}

JS(js_set_debug) {
  const int previous = get_debug();
  if (argc == 1) {
    JS_PROP_INT(level, argv[0]);
    set_debug(level);
  }
  rval.setNumber(previous);
    return true;
}

JS(get_width) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  auto *screen = owner->screens.begin();
  if (!screen)
    JS_ERROR("no screen registered");
  rval.set(JS::Int32Value(screen->geo.w));
  return true;
}

JS(get_height) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  auto *screen = owner->screens.begin();
  if (!screen)
    JS_ERROR("no screen registered");
  rval.set(JS::Int32Value(screen->geo.h));
  return true;
}

JS(set_resolution) {
  JS_CHECK_ARGC(2);
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  auto *screen = owner->screens.selected();
  if (!screen)
    JS_ERROR("no screen registered");
  int32_t width, height;
  if (!js_get_int(cx, argv[0], width) || !js_get_int(cx, argv[1], height))
    return false;
  if (width <= 0 || height <= 0)
    JS_ERROR("set_resolution requires positive dimensions");
  script_thread::on_host([&] { screen->resize(width, height); });
  return true;
}


#if defined (HAVE_DARWIN) || defined (HAVE_FREEBSD)
static int dir_selector(struct dirent *dir) 
#else
static int dir_selector(const struct dirent *dir) 
#endif
{
  if(dir->d_name[0]=='.') return(0); // remove hidden files
  return(1);
}
JS(freej_scandir) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx);
  JSString *str;
  JS::RootedValue val(cx);
#if defined (HAVE_DARWIN) || defined (HAVE_FREEBSD)
  struct dirent **filelist;
#else
  struct dirent **filelist;
#endif
  int found;
  int c = 0;

  JS_CHECK_ARGC(1);
  std::string dir;
  if (!js_get_string(cx, argv[0], dir))
    return false;
  
  found = scandir(dir.c_str(),&filelist,dir_selector,alphasort);
  if(found<0) {
    error("scandir error: %s",strerror(errno));
    return true; // fatal error
  }

  arr = JS::NewArrayObject(cx, 0); // create void array
  if (!arr) {
    for (int i = 0; i < found; ++i)
      free(filelist[i]);
    free(filelist);
    return false;
  }

  // now fill up the array  
  while(found--) {
    char tmp[512];
    snprintf(tmp,512,"%s/%s",dir.c_str(), filelist[found]->d_name);
    free(filelist[found]);
    str = js_new_utf8_string(cx, tmp, strlen(tmp));
    if (str) val.setString(str);
    if (!str || !JS_SetElement(cx, arr, c++, val)) {
      while (found--)
        free(filelist[found]);
      free(filelist);
      return false;
    }
  }
  free(filelist);

  rval.set(JS::ObjectOrNullValue( arr ));
  return true;
}

JS(freej_echo) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return false;
  fprintf(stdout, "%s\n", message.c_str());
  return true;
}

JS(freej_echo_func) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return false;
  func("%s", message.c_str());
  return true;
}

JS(freej_strstr) {
  if (argc < 2) {
    JS_ReportErrorUTF8(cx, "strstr requires two strings");
    return false;
  }
  std::string haystack, needle;
  if (!js_get_string(cx, argv[0], haystack) || !js_get_string(cx, argv[1], needle))
    return false;
  rval.setNumber(strstr(haystack.c_str(), needle.c_str()) != nullptr);
    return true;
}
  
// Serialized inputs use the same JSON parser and precedence rules as a saved edit.
JS(resolve_title_style) {
  JS_CHECK_ARGC(3);
  std::string design_json, cue_json, format;
  if (!js_get_string(cx, argv[0], design_json) || !js_get_string(cx, argv[1], cue_json) ||
      !js_get_string(cx, argv[2], format)) return false;
  try {
    if (format != "portrait" && format != "landscape" && format != "square")
      throw freej_edit::Error("invalid_request", "/format", "unknown canvas format");
    auto design = freej_edit::Json::parse(design_json);
    freej_edit::validate_design(design);
    auto resolved = freej_edit::resolve_title(design, freej_edit::Json::parse(cue_json), format, "/cue").dump();
    JS::RootedString json(cx, js_new_utf8_string(cx, resolved.data(), resolved.size()));
    return json && JS_ParseJSON(cx, json, rval);
  } catch (const freej_edit::Error &e) {
    JS_ReportErrorUTF8(cx, "%s: %s", e.field.c_str(), e.message.c_str());
    return false;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
}

JS(read_file) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  std::string encoding;
  if (argc > 1 && (!js_get_string(cx, argv[1], encoding) || encoding != "utf-8")) {
    if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "expected utf-8 encoding");
    return false;
  }
  FILE *fd = fopen(file.c_str(), "rb");
  if (!fd) {
    error("read_file failed for %s: %s", file.c_str(), strerror(errno));
    rval.set(JS::NullValue());
    return true;
  }

  fseek(fd, 0, SEEK_END);
  const long length = ftell(fd);
  rewind(fd);
  char *bytes = length < 0 ? nullptr : static_cast<char *>(malloc(size_t(length) + 1));
  if (!bytes) {
    fclose(fd);
    if (length < 0)
      JS_ReportErrorUTF8(cx, "could not measure file %s", file.c_str());
    else
      JS_ReportOutOfMemory(cx);
    return false;
  }
  const size_t count = fread(bytes, 1, length, fd);
  const bool failed = ferror(fd);
  fclose(fd);
  JSString *text = nullptr;
  if (!failed) text = encoding.empty() ? JS_NewStringCopyN(cx, bytes, count) : js_new_utf8_string(cx, bytes, count);
  free(bytes);
  if (failed)
    JS_ReportErrorUTF8(cx, "could not read file %s", file.c_str());
  if (!text)
    return false;
  rval.set(JS::StringValue(text));
  act("file loaded: %s", file.c_str());
  return true;
}



JS(file_to_strings) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  std::unique_ptr<FILE, decltype(&fclose)> fd(fopen(file.c_str(), "rb"), fclose);
  if (!fd) {
    error("file_to_strings failed for %s: %s", file.c_str(), strerror(errno));
    rval.set(JS::NullValue());
    return true;
  }
  JS::RootedObject array(cx, JS::NewArrayObject(cx, 0));
  if (!array)
    return false;

  std::string word;
  int index = 0;
  try {
    for (int c = fgetc(fd.get()); ; c = fgetc(fd.get())) {
      if (c >= 0x80 || (c != EOF && isgraph(c))) {
        word.push_back(static_cast<char>(c));
      } else if (!word.empty()) {
        JSString *text = js_new_utf8_string(cx, word.data(), word.size());
        if (!text)
          return false;
        JS::RootedValue value(cx, JS::StringValue(text));
        if (!JS_SetElement(cx, array, index++, value))
          return false;
        word.clear();
      }
      if (c == EOF)
        break;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  if (ferror(fd.get()))
    JS_ERROR("could not read word list");
  rval.set(JS::ObjectOrNullValue(array));
  return true;
}

// debugging commodity
// run freej with -D3 to see this
JS(debug) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return false;
  func("%s", message.c_str());
  return true;
}


JS(rand) {
  JsParser *parser = js_get_parser(cx);
  if (!parser) return false;
  rval.setNumber(parser->next_random());
  return true;
}

JS(srand) {
  JsParser *parser = js_get_parser(cx);
  if (!parser)
    return false;
  int32_t seed;
  if (argc == 0)
    seed = static_cast<int32_t>(time(nullptr));
  else if (!js_get_int(cx, argv[0], seed))
    return false;
  parser->seed_random(seed);
  return true;
}


////////////////////////////////
// Linklist Entry Methods

JS(entry_down) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 if(! lay->down() )
   warning("cannot move %s down", lay->name);
 
 return true;
}
JS(entry_up) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 if(! lay->up() )
   warning("cannot move %s up", lay->name);

 return true;
}

JS(entry_move) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 JS_CHECK_ARGC(1);
 JS_PROP_INT(pos, argv[0]);
 if( ! lay->move(pos) )
   warning("cannot move %s to position %u", lay->name, pos);

 return true;
}

static bool adjacent_entry(JSContext *cx, JS::HandleObject obj, JS::MutableHandleValue rval, bool forward) {
  auto *current = static_cast<Entry *>(js_private(obj));
  if (!current || !current->list) {
    rval.set(JS::BooleanValue(false));
    return true;
  }
  Entry *neighbor = forward ? current->next : current->prev;
  const bool screen = JS::GetClass(obj) == &screen_class;
  JS::RootedObject wrapper(cx);
  if (screen) {
    auto *screens = static_cast<Linklist<ViewPort> *>(current->list);
    auto *viewport = neighbor ? static_cast<ViewPort *>(neighbor)
                              : (forward ? screens->begin() : screens->end());
    wrapper = js_new_wrapper(cx, &screen_class);
    if (!wrapper || !js_set_private(wrapper, viewport))
      return false;
  } else {
    auto *layers = static_cast<Linklist<Layer> *>(current->list);
    auto *layer = neighbor ? static_cast<Layer *>(neighbor)
                           : (forward ? layers->begin() : layers->end());
    wrapper = js_layer_object(cx, layer, obj);
    if (!wrapper)
      return false;
  }
  rval.set(JS::ObjectOrNullValue(wrapper));
  return true;
}

JS(entry_next) {
  return adjacent_entry(cx, obj, rval, true);
}

JS(entry_prev) {
  return adjacent_entry(cx, obj, rval, false);
}

JS(entry_select) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  Entry *tmp;

  GET_LAYER(Layer);

  // select only one
  lay->sel(true);

  // deselects all others in the list
  tmp = lay->prev;
  while(tmp) {
    tmp->sel(false);
    tmp = tmp->prev;
  }
  tmp = lay->next;
  while(tmp) {
    tmp->sel(false);
    tmp = tmp->next;
  }
  
  return true;
}

JS(include_javascript_file) {
  if (argc < 1)
    JS_ERROR("missing argument");

  JsParser *js = js_get_parser(cx);
  std::string script;
  if (!js || !js_get_string(cx, argv[0], script))
    return false;
  if (script.find('\0') != std::string::npos) {
    JS_ReportErrorUTF8(cx, "include path contains a NUL character");
    return false;
  }
  if (!js->include(cx, script.c_str()))
    error("javascript include not found: \"%s\"", script.c_str());
  return true;
}

JS(open_show_js) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  std::string path;
  if (!parser || !js_get_string(cx, argv[0], path))
    return false;
  if (path.find('\0') != std::string::npos)
    JS_ERROR("show path contains a NUL character");
  rval.setNumber(parser->open_show(path.c_str()));
    return true;
}

JS(show_id_js) {
  JsParser *parser = js_get_parser(cx);
  if (!parser) return false;
  rval.setNumber(parser->show_id(cx));
  return true;
}

JS(unload_show_js) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  double id;
  if (!parser || !js_get_double(cx, argv[0], id))
    return false;
  const bool valid = id >= 1 && id <= JsParser::max_show_id && std::trunc(id) == id;
  rval.set(JS::BooleanValue(valid && parser->unload_show(static_cast<ShowId>(id))));
  return true;
}

JS(execute_javascript_command) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  std::string script;
  if (!parser || !js_get_string(cx, argv[0], script))
    return false;
  const int result = parser->use(cx, obj, script.c_str());
  if (!result) {
    error("JS include('%s') failed", script.c_str());
    return false;
  }
  rval.setInt32(result);
  return true;
}

// XXX - are we sure that we really want to expose such a function? :/
JS(system_exec) {
  JS_CHECK_ARGC(1);
  try {
    std::vector<std::string> arguments(argc);
    std::vector<char *> command(argc + 1, nullptr);
    for (unsigned i = 0; i < argc; ++i) {
      if (!js_get_string(cx, argv[i], arguments[i]))
        return false;
      command[i] = arguments[i].data();
    }
    const pid_t child = fork();
    if (child == 0) {
      execvp(command[0], command.data());
      _exit(127);
    }
    if (child < 0) {
      JS_ReportErrorUTF8(cx, "could not start process: %s", strerror(errno));
      return false;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  return true;
}

JS(reset_js) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  rval.set(JS::BooleanValue(true));
  owner->reset();
  return true;
}

