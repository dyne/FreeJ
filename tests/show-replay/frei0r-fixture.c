/* Instrumented directory module. Test builds supply an ID and plugin type. */
#include <frei0r.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef TEMPORAL
#define TEMPORAL 0
#endif

struct effect {
  unsigned width, height;
  double enabled, amount;
  f0r_param_color_t color;
  f0r_param_position_t point;
  char *text;
  unsigned history;
};

static unsigned live, initialized;
static char metadata_names[5][16];
static void event(const char *name) {
  FILE *file = fopen(getenv("FREEJ_EFFECT_TRACE"), "a");
  if (!file) abort();
  fprintf(file, "%s %s\n", ID, name);
  fclose(file);
}

int f0r_init(void) {
  if (initialized++) abort();
#ifdef FAIL_INIT
  event("init-failed");
  return 0;
#else
  const char *names[] = {"toggle", "amount", "color", "position", "text"};
  for (int i = 0; i < 5; ++i) strcpy(metadata_names[i], names[i]);
  event("init");
  return 1;
#endif
}

#ifndef MISSING_DEINIT
void f0r_deinit(void) {
  if (live || initialized != 1) abort();
  initialized = 0;
  event("deinit");
}
#endif

void f0r_get_plugin_info(f0r_plugin_info_t *info) {
  if (!initialized) abort();
  *info = (f0r_plugin_info_t){TITLE, "FreeJ tests", KIND, MODEL, 1, 1, 0, 5, ID};
}

void f0r_get_param_info(f0r_param_info_t *param, int i) {
  if (i < 0 || i > 4) abort();
  *param = (f0r_param_info_t){metadata_names[i], i, metadata_names[i]};
}

f0r_instance_t f0r_construct(unsigned w, unsigned h) {
  if (!initialized) abort();
  if (w == 88) { event("construct-failed"); return NULL; }
  struct effect *fx = calloc(1, sizeof(*fx));
  if (!fx) return NULL;
  fx->width = w;
  fx->height = h;
  fx->enabled = 0.75;
  fx->text = strdup("default text");
  if(!fx->text) { free(fx);return NULL; }
  /* Like frei0r.hpp, construction invalidates the borrowed metadata strings. */
  for (int i = 0; i < 5; ++i) strcpy(metadata_names[i], "retired");
  live++;
  event("construct");
  return fx;
}

void f0r_destruct(f0r_instance_t instance) {
  if (!instance || !live--) abort();
  free(((struct effect *)instance)->text);
  free(instance);
  event("destruct");
}

void f0r_set_param_value(f0r_instance_t inst, f0r_param_t value, int i) {
  struct effect *fx = inst;
  if (getenv("FREEJ_EFFECT_TRACE_SETS")) {
    if (i == 0) event(*(double *)value == 1.0 ? "set-true" : "set-false");
    if (i == 1) event(*(double *)value == 0.25 ? "quarter" : "other-amount");
    if (i == 3) {
      f0r_param_position_t *point = value;
      event(point->x == 0.25 && point->y == 0.75 ? "position" : "other-position");
    }
  }
  switch (i) {
    case 0: fx->enabled = *(f0r_param_bool *)value; break;
    case 1: fx->amount = *(f0r_param_double *)value; break;
    case 2: fx->color = *(f0r_param_color_t *)value; break;
    case 3: fx->point = *(f0r_param_position_t *)value; break;
    case 4: {
      char *copy=strdup(*(char **)value);
      if(!copy) abort();
      free(fx->text);fx->text=copy;
      break;
    }
    default: abort();
  }
}

void f0r_get_param_value(f0r_instance_t inst, f0r_param_t value, int i) {
  struct effect *fx = inst;
  switch (i) {
    case 0: *(f0r_param_bool *)value = fx->enabled; break;
    case 1: *(f0r_param_double *)value = fx->amount; break;
    case 2: *(f0r_param_color_t *)value = fx->color; break;
    case 3: *(f0r_param_position_t *)value = fx->point; break;
    case 4: *(char **)value = fx->text; break;
    default: abort();
  }
}

void f0r_update(f0r_instance_t inst, double time, const uint32_t *input, uint32_t *output) {
  struct effect *fx = inst;
  if ((uintptr_t)input % 16 || (uintptr_t)output % 16 ||
      (!!input != (KIND == F0R_PLUGIN_TYPE_FILTER))) abort();
  if(TEMPORAL) {
    fx->history+=(unsigned)(fx->amount*100+0.5)+(unsigned)strlen(fx->text)+1;
    for(unsigned i=0;i<fx->width*fx->height;++i)
      output[i]=(input[i]&UINT32_C(0xff000000))|(fx->history&255)*UINT32_C(0x00010101);
    return;
  }
#ifdef EDITOR_PARAMETERS
  memcpy(output, input, fx->width * fx->height * 4);
  unsigned char *p = (unsigned char *)output;
  p[0] = (unsigned char)(fx->amount * 255 + 0.5);
  p[1] = fx->enabled >= 0.5 ? 255 : 0;
  p[2] = (unsigned char)(fx->color.r * 255 + 0.5);
  p[3] = 255;
  p[4] = (unsigned char)(fx->point.x * 255 + 0.5);
  p[5] = (unsigned char)(fx->point.y * 255 + 0.5);
  p[6] = (unsigned char)(time * 255 + 0.5);
  p[7] = 255;
  p[8] = (unsigned char)strlen(fx->text);
#else
  for (unsigned i = 0; i < fx->width * fx->height; ++i)
    output[i] = input ? input[i] : UINT32_C(0xef563412);
  if (input) ((unsigned char *)(output + 1))[0] ^= 0xff;
  output[0] = (uint32_t)(100 * time);
  memcpy(output + 2, &time, sizeof(time));
#endif
}

void f0r_update2(f0r_instance_t inst, double time, const uint32_t *a,
                 const uint32_t *b, const uint32_t *c, uint32_t *out) {
  struct effect *fx = inst;
  if (!a || !b || (!!c != (KIND == F0R_PLUGIN_TYPE_MIXER3)) ||
      (uintptr_t)a % 16 || (uintptr_t)b % 16 || (uintptr_t)c % 16 ||
      (uintptr_t)out % 16 || out == a || out == b || out == c ||
      (KIND != F0R_PLUGIN_TYPE_MIXER2 && KIND != F0R_PLUGIN_TYPE_MIXER3)) abort();
  for (unsigned i = 0; i < fx->width * fx->height; ++i) {
    const unsigned char *x = (const unsigned char *)(a+i);
    const unsigned char *y = (const unsigned char *)(b+i);
    const unsigned char *z = (const unsigned char *)((c ? c : b)+i);
    unsigned char *o = (unsigned char *)(out+i);
    o[0] = x[0]; o[1] = y[1]; o[2] = z[2]; o[3] = x[3];
  }
  memcpy(out + fx->width * fx->height - 2, &time, sizeof(time));
  /* A hostile plugin must only damage the host's private input copy. */
  ((uint32_t *)a)[0] = 0;
  event("update2");
}

