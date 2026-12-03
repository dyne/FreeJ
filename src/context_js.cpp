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

#include <dirent.h>
#include <cmath>

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <jsparser.h>
#include <video_encoder.h>
#include <controller.h>
//#include <fps.h>

// global environment class
JSClass global_class = {
  "Freej", JSCLASS_NEW_RESOLVE | JSCLASS_GLOBAL_FLAGS | JSCLASS_GLOBAL_FLAGS,
  JS_PropertyStub,  JS_PropertyStub,
  JS_PropertyStub,  JS_PropertyStub,
  JS_EnumerateStub, JS_ResolveStub,
  JS_ConvertStub,   JS_FinalizeStub
};

JSFunctionSpec global_functions[] = {
    /*    name          native			nargs    */
    {"cafudda",         cafudda,                1},
    {"run",             cafudda,                1},
    {"quit",            quit,                   0},
    {"add_screen",	add_screen,		1},
    {"rem_screen",	rem_screen,		1},
    {"add_layer",       ctx_add_layer,          1},
    //    {"selected_layer",  selected_screen,        0},
    {"debug",           debug,                  1},
    {"set_debug",       js_set_debug,           0},
    {"rand",            rand,                   0},
    {"srand",           srand,                  1},
    {"pause",           pause,                  0},
    {"fullscreen",      fullscreen,             0},
    {"set_clear_all",   set_clear_all,          0},
    {"unset_clear_all", unset_clear_all,        0},
    {"set_fps",         set_fps,                1},
    {"get_width",       get_width,              0},
    {"get_height",      get_height,             0},      
    {"set_resolution",  set_resolution,         2},
    {"scandir",         freej_scandir,          1},
    {"echo",            freej_echo,             1},
    {"echo_func",       freej_echo_func,        1},
    {"strstr",          freej_strstr,           2},
    //    {"stream_start",    stream_start,           0},
    //    {"stream_stop",     stream_stop,            0},
    {"read_file", read_file, 1},
    {"file_to_strings", file_to_strings,        1},
    {"register_controller", register_controller, 1},
    {"rem_controller",  rem_controller, 1},
    {"register_encoder", register_encoder, 1},
    {"include",         include_javascript_file, 1},
    {"open_show",      open_show_js,            1},
    {"show_id",        show_id_js,              0},
    {"unload_show",    unload_show_js,          1},
    {"use",		execute_javascript_command, 1},
    {"exec",            system_exec,            1},
    {"list_filters",    list_filters,           0},
    {"gc",		js_gc,			0},
    {"reset",		reset_js,		0},
    {0}
};

JS(js_gc) {
	//JS_GC(cx);
	return JS_TRUE;
    //    env->js->gc();
}

JS(cafudda) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  jsdouble seconds = 0;
  if (argc && !js_get_double(cx, argv[0], seconds))
    return JS_FALSE;
  owner->cafudda(seconds);
  return JS_TRUE;
}

JS(pause) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  owner->pause = !owner->pause;
  return JS_TRUE;
}

JS(quit) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  owner->quit = true;
  return JS_TRUE;
}


JS(rem_screen) {
  JS_CHECK_ARGC(1);
  auto *screen = static_cast<ViewPort *>(js_get_native(cx, argv[0], &screen_class));
  if (!screen)
    JS_ERROR("argument is not an initialized Screen");
  warning("Context::rem_screen TODO");
  return JS_TRUE;
}

JS(add_screen) {
  JS_CHECK_ARGC(1);
  auto *screen = static_cast<ViewPort *>(js_get_native(cx, argv[0], &screen_class));
  if (!screen)
    JS_ERROR("argument is not an initialized Screen");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = BOOLEAN_TO_JSVAL(owner->add_screen(screen));
  return JS_TRUE;
}

JS(ctx_add_layer) {
  JS_CHECK_ARGC(1);
  auto *layer = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if (!layer)
    JS_ERROR("argument is not a Layer");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = BOOLEAN_TO_JSVAL(owner->add_layer(layer));
  return JS_TRUE;
}

JS(list_filters) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  JSObject *array = JS_NewArrayObject(cx, 0, nullptr);
  if (!array)
    return JS_FALSE;
  int i = 0;
  for (auto *filter = owner->filters.begin(); filter; filter = static_cast<Filter *>(filter->next)) {
    JSString *name = js_new_utf8_string(cx, filter->name, strlen(filter->name));
    if (!name)
      return JS_FALSE;
    jsval value = STRING_TO_JSVAL(name);
    if (!JS_SetElement(cx, array, i++, &value))
      return JS_FALSE;
  }
  *rval = OBJECT_TO_JSVAL(array);
  return JS_TRUE;
}

JS(register_controller) {
  JS_CHECK_ARGC(1);
  auto *controller = static_cast<Controller *>(js_get_native(cx, argv[0], &js_ctrl_class));
  if (!controller)
    JS_ERROR("argument is not a Controller");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = BOOLEAN_TO_JSVAL(owner->register_controller(controller));
  return JS_TRUE;
}

JS(rem_controller) {
  JS_CHECK_ARGC(1);
  auto *controller = static_cast<Controller *>(js_get_native(cx, argv[0], &js_ctrl_class));
  if (!controller)
    JS_ERROR("argument is not a Controller");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = BOOLEAN_TO_JSVAL(owner->rem_controller(controller));
  return JS_TRUE;
}

#ifdef WITH_OGGTHEORA
JS(register_encoder) {
  JS_CHECK_ARGC(1);
  auto *encoder = static_cast<VideoEncoder *>(js_get_native(cx, argv[0], &js_vid_enc_class));
  if (!encoder)
    JS_ERROR("argument is not a VideoEncoder");
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = BOOLEAN_TO_JSVAL(owner->add_encoder(encoder));
  return JS_TRUE;
}
#endif

JS(fullscreen) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  auto *screen = owner->screens.selected();
  if (!screen)
    JS_ERROR("no screen registered");
  screen->fullscreen();
  return JS_TRUE;
}

JS(set_clear_all) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  owner->clear_all = true;
  return JS_TRUE;
}

JS(unset_clear_all) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  owner->clear_all = false;
  return JS_TRUE;
}

JS(set_fps) {
  if (argc < 1) {
    JS_ReportError(cx, "set_fps requires a rate");
    return JS_FALSE;
  }
  Context *owner = js_get_owner(cx);
  jsint fps;
  if (!owner || !js_get_int(cx, argv[0], fps))
    return JS_FALSE;
  if (fps <= 0) {
    JS_ReportError(cx, "set_fps requires a positive rate");
    return JS_FALSE;
  }
  owner->fps.set(fps);
  return JS_TRUE;
}

JS(js_set_debug) {
  const int previous = get_debug();
  if (argc == 1) {
    JS_PROP_INT(level, argv[0]);
    set_debug(level);
  }
  return JS_NewNumberValue(cx, previous, rval);
}

JS(get_width) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  auto *screen = owner->screens.begin();
  if (!screen)
    JS_ERROR("no screen registered");
  *rval = INT_TO_JSVAL(screen->geo.w);
  return JS_TRUE;
}

JS(get_height) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  auto *screen = owner->screens.begin();
  if (!screen)
    JS_ERROR("no screen registered");
  *rval = INT_TO_JSVAL(screen->geo.h);
  return JS_TRUE;
}

JS(set_resolution) {
  JS_CHECK_ARGC(2);
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  auto *screen = owner->screens.selected();
  if (!screen)
    JS_ERROR("no screen registered");
  jsint width, height;
  if (!js_get_int(cx, argv[0], width) || !js_get_int(cx, argv[1], height))
    return JS_FALSE;
  if (width <= 0 || height <= 0)
    JS_ERROR("set_resolution requires positive dimensions");
  screen->resize(width, height);
  return JS_TRUE;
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
  JSObject *arr;
  JSString *str;
  jsval val;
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
    return JS_FALSE;
  
  found = scandir(dir.c_str(),&filelist,dir_selector,alphasort);
  if(found<0) {
    error("scandir error: %s",strerror(errno));
    return JS_TRUE; // fatal error
  }

  arr = JS_NewArrayObject(cx, 0, NULL); // create void array
  if (!arr) {
    for (int i = 0; i < found; ++i)
      free(filelist[i]);
    free(filelist);
    return JS_FALSE;
  }

  // now fill up the array  
  while(found--) {
    char tmp[512];
    snprintf(tmp,512,"%s/%s",dir.c_str(), filelist[found]->d_name);
    free(filelist[found]);
    str = js_new_utf8_string(cx, tmp, strlen(tmp));
    if (!str) {
      while (found--)
        free(filelist[found]);
      free(filelist);
      return JS_FALSE;
    }
    val = STRING_TO_JSVAL(str);    
    JS_SetElement(cx, arr, c, &val );
    c++;
  }
  free(filelist);

  *rval = OBJECT_TO_JSVAL( arr );
  return JS_TRUE;
}

JS(freej_echo) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return JS_FALSE;
  fprintf(stdout, "%s\n", message.c_str());
  return JS_TRUE;
}

JS(freej_echo_func) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return JS_FALSE;
  func("%s", message.c_str());
  return JS_TRUE;
}

JS(freej_strstr) {
  if (argc < 2) {
    JS_ReportError(cx, "strstr requires two strings");
    return JS_FALSE;
  }
  std::string haystack, needle;
  if (!js_get_string(cx, argv[0], haystack) || !js_get_string(cx, argv[1], needle))
    return JS_FALSE;
  return JS_NewNumberValue(cx, strstr(haystack.c_str(), needle.c_str()) != nullptr, rval);
}
  
JS(read_file) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return JS_FALSE;
  FILE *fd = fopen(file.c_str(), "rb");
  if (!fd) {
    error("read_file failed for %s: %s", file.c_str(), strerror(errno));
    *rval = JSVAL_NULL;
    return JS_TRUE;
  }

  fseek(fd, 0, SEEK_END);
  const long length = ftell(fd);
  rewind(fd);
  char *bytes = length < 0 ? nullptr : static_cast<char *>(malloc(size_t(length) + 1));
  if (!bytes) {
    fclose(fd);
    if (length < 0)
      JS_ReportError(cx, "could not measure file %s", file.c_str());
    else
      JS_ReportOutOfMemory(cx);
    return JS_FALSE;
  }
  const size_t count = fread(bytes, 1, length, fd);
  const bool failed = ferror(fd);
  fclose(fd);
  JSString *text = failed ? nullptr : JS_NewStringCopyN(cx, bytes, count);
  free(bytes);
  if (failed)
    JS_ReportError(cx, "could not read file %s", file.c_str());
  if (!text)
    return JS_FALSE;
  *rval = STRING_TO_JSVAL(text);
  act("file loaded: %s", file.c_str());
  return JS_TRUE;
}



JS(file_to_strings) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return JS_FALSE;
  std::unique_ptr<FILE, decltype(&fclose)> fd(fopen(file.c_str(), "rb"), fclose);
  if (!fd) {
    error("file_to_strings failed for %s: %s", file.c_str(), strerror(errno));
    *rval = JSVAL_NULL;
    return JS_TRUE;
  }
  JSObject *array = JS_NewArrayObject(cx, 0, nullptr);
  if (!array)
    return JS_FALSE;

  std::string word;
  int index = 0;
  try {
    for (int c = fgetc(fd.get()); ; c = fgetc(fd.get())) {
      if (c >= 0x80 || (c != EOF && isgraph(c))) {
        word.push_back(static_cast<char>(c));
      } else if (!word.empty()) {
        JSString *text = js_new_utf8_string(cx, word.data(), word.size());
        if (!text)
          return JS_FALSE;
        jsval value = STRING_TO_JSVAL(text);
        if (!JS_SetElement(cx, array, index++, &value))
          return JS_FALSE;
        word.clear();
      }
      if (c == EOF)
        break;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return JS_FALSE;
  }
  if (ferror(fd.get()))
    JS_ERROR("could not read word list");
  *rval = OBJECT_TO_JSVAL(array);
  return JS_TRUE;
}

// debugging commodity
// run freej with -D3 to see this
JS(debug) {
  JS_CHECK_ARGC(1);
  std::string message;
  if (!js_get_string(cx, argv[0], message))
    return JS_FALSE;
  func("%s", message.c_str());
  return JS_TRUE;
}


JS(rand) {
  JsParser *parser = js_get_parser(cx);
  return parser && JS_NewNumberValue(cx, parser->next_random(), rval);
}

JS(srand) {
  JsParser *parser = js_get_parser(cx);
  if (!parser)
    return JS_FALSE;
  jsint seed;
  if (argc == 0)
    seed = static_cast<jsint>(time(nullptr));
  else if (!js_get_int(cx, argv[0], seed))
    return JS_FALSE;
  parser->seed_random(seed);
  return JS_TRUE;
}


////////////////////////////////
// Linklist Entry Methods

JS(entry_down) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 if(! lay->down() )
   warning("cannot move %s down", lay->name);
 
 return JS_TRUE;
}
JS(entry_up) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 if(! lay->up() )
   warning("cannot move %s up", lay->name);

 return JS_TRUE;
}

JS(entry_move) {
 func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

 GET_LAYER(Layer);

 JS_CHECK_ARGC(1);
 JS_PROP_INT(pos, argv[0]);
 if( ! lay->move(pos) )
   warning("cannot move %s to position %u", lay->name, pos);

 return JS_TRUE;
}

static JSBool adjacent_entry(JSContext *cx, JSObject *obj, jsval *rval, bool forward) {
  auto *current = static_cast<Entry *>(JS_GetPrivate(cx, obj));
  if (!current || !current->list) {
    *rval = JSVAL_FALSE;
    return JS_TRUE;
  }
  Entry *neighbor = forward ? current->next : current->prev;
  const bool screen = JS_GET_CLASS(cx, obj) == &screen_class;
  JSObject *wrapper;
  if (screen) {
    auto *screens = static_cast<Linklist<ViewPort> *>(current->list);
    auto *viewport = neighbor ? static_cast<ViewPort *>(neighbor)
                              : (forward ? screens->begin() : screens->end());
    wrapper = JS_NewObject(cx, &screen_class, nullptr, obj);
    if (!wrapper || !JS_SetPrivate(cx, wrapper, viewport))
      return JS_FALSE;
  } else {
    auto *layers = static_cast<Linklist<Layer> *>(current->list);
    auto *layer = neighbor ? static_cast<Layer *>(neighbor)
                           : (forward ? layers->begin() : layers->end());
    wrapper = js_layer_object(cx, layer, obj);
    if (!wrapper)
      return JS_FALSE;
  }
  *rval = OBJECT_TO_JSVAL(wrapper);
  return JS_TRUE;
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
  
  return JS_TRUE;
}

JS(include_javascript_file) {
  if (argc < 1)
    JS_ERROR("missing argument");

  JsParser *js = js_get_parser(cx);
  std::string script;
  if (!js || !js_get_string(cx, argv[0], script))
    return JS_FALSE;
  if (script.find('\0') != std::string::npos) {
    JS_ReportError(cx, "include path contains a NUL character");
    return JS_FALSE;
  }
  if (!js->include(cx, script.c_str()))
    error("javascript include not found: \"%s\"", script.c_str());
  return JS_TRUE;
}

JS(open_show_js) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  std::string path;
  if (!parser || !js_get_string(cx, argv[0], path))
    return JS_FALSE;
  if (path.find('\0') != std::string::npos)
    JS_ERROR("show path contains a NUL character");
  return JS_NewNumberValue(cx, parser->open_show(path.c_str()), rval);
}

JS(show_id_js) {
  JsParser *parser = js_get_parser(cx);
  return parser && JS_NewNumberValue(cx, parser->show_id(cx), rval);
}

JS(unload_show_js) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  double id;
  if (!parser || !js_get_double(cx, argv[0], id))
    return JS_FALSE;
  const bool valid = id >= 1 && id <= JsParser::max_show_id && std::trunc(id) == id;
  *rval = BOOLEAN_TO_JSVAL(valid && parser->unload_show(static_cast<ShowId>(id)));
  return JS_TRUE;
}

JS(execute_javascript_command) {
  JS_CHECK_ARGC(1);
  JsParser *parser = js_get_parser(cx);
  std::string script;
  if (!parser || !js_get_string(cx, argv[0], script))
    return JS_FALSE;
  const int result = parser->use(cx, obj, script.c_str());
  if (!result) {
    error("JS include('%s') failed", script.c_str());
    return JS_FALSE;
  }
  *rval = result;
  return JS_TRUE;
}

// XXX - are we sure that we really want to expose such a function? :/
JS(system_exec) {
  JS_CHECK_ARGC(1);
  try {
    std::vector<std::string> arguments(argc);
    std::vector<char *> command(argc + 1, nullptr);
    for (uintN i = 0; i < argc; ++i) {
      if (!js_get_string(cx, argv[i], arguments[i]))
        return JS_FALSE;
      command[i] = arguments[i].data();
    }
    const pid_t child = fork();
    if (child == 0) {
      execvp(command[0], command.data());
      _exit(127);
    }
    if (child < 0) {
      JS_ReportError(cx, "could not start process: %s", strerror(errno));
      return JS_FALSE;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return JS_FALSE;
  }
  return JS_TRUE;
}

JS(reset_js) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  *rval = JSVAL_TRUE;
  owner->reset();
  return JS_TRUE;
}

