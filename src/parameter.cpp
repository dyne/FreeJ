/*  FreeJ - Parameter class implementation
 *  (c) Copyright 2007-2009 Denis Rojo <jaromil@dyne.org>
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

 $Id$

 */

#include <config.h>
#include <parameter.h>

#include <stdio.h>
#include <stdlib.h>
#include <cmath>
#include <string>
#include <jutils.h>

const char *Parameter::type_name(Type type) {
  switch(type) {
    case BOOL:return "boolean";case NUMBER:return "number";case COLOR:return "color";
    case POSITION:return "position";case STRING:return "string";
  }
  return "unknown";
}

Parameter::Parameter(Parameter::Type param_type)
  : Entry()
{
  value_size = 0;
  switch(param_type) {
    case Parameter::BOOL:
      value_size = sizeof(bool);
      break;
    case Parameter::NUMBER:
      value_size = sizeof(double);
      break;
    case Parameter::COLOR:
      value_size = sizeof(double) * 3;
      break;
    case Parameter::POSITION:
      value_size = sizeof(double) * 2;
      break;
    case Parameter::STRING:
      value_size = sizeof(char) * 512;
      break;
    default:
      error("parameter initialized with unknown type: %u", param_type);
  }
  if (value_size) {
      value = calloc(1, value_size);
      min_value = calloc(1, value_size);
      max_value = calloc(1, value_size);
  }
  changed = false;
  multiplier = 1.0;

  type = param_type;

  layer_set_f = NULL;
  layer_get_f = NULL;
  filter_set_f = NULL;
  filter_get_f = NULL;

  set_name("unnamed");
  strcpy(description, " ");
}

Parameter::~Parameter() {
  free(value);
  free(min_value);
  free(max_value);
}


bool Parameter::set(void *val) {
  if (!val || !value) return false;
  if (type==NUMBER || type==POSITION || type==COLOR) {
    auto *components=static_cast<const double *>(val);
    const unsigned count=type==COLOR ? 3:type==POSITION ? 2:1;
    for(unsigned i=0;i<count;++i)
      if(!std::isfinite(components[i]) || components[i]<0 || components[i]>1) return false;
  }
  ////////////////////////////////////////
  if(type == Parameter::NUMBER) {
    double v = *(double*)val;
    func("%s NUMBER %g (mult %g)",__PRETTY_FUNCTION__, v, multiplier);
    // range check (input is always 0.0 - 1.0)
    if((v<0.0) || (v>1.0)) {
      error("%s parameter: value %.2f out of range", name, v);
      return(false);
    }
    // apply multiplier for internal value storage
    if(multiplier!= 1.0)
      v = v * multiplier;
    func("parameter %s set to %.2f", name, v);
    // store value
    *(double*)value = v;
    
    //////////////////////////////////////
  } else if(type == Parameter::BOOL) {

    *(bool*)value = *(bool*)val;
    
    //    act("filter %s parameter %s set to: %e", name, param->name, (double*)value);
    //////////////////////////////////////
  } else if (type == Parameter::POSITION) {
    
    ((double*)value)[0] = ((double*)val)[0];
    ((double*)value)[1] = ((double*)val)[1];
    
    //////////////////////////////////////
  } else if (type==Parameter::COLOR) {

    ((double*)value)[0] = ((double*)val)[0];
    ((double*)value)[1] = ((double*)val)[1];
    ((double*)value)[2] = ((double*)val)[2];
    
    //////////////////////////////////////
  } else if (type==Parameter::STRING) {
    // Copy before reallocating: val may point into our current owned value.
    constexpr size_t limit=1024*1024;
    const auto length=strnlen(static_cast<const char *>(val),limit+1);
    if(length>limit) return false;
    const std::string owned(static_cast<const char *>(val),length);
    if(length+1>value_size) {
      void *replacement=realloc(value,length+1);
      if(!replacement) return false;
      value=replacement;value_size=length+1;
    }
    memcpy(value,owned.c_str(),length+1);

  } else {
    error("attempt to set value for a parameter of unknown type: %u", type);
    return false;
  }

  changed = true;
  return true;
}

void *Parameter::get() {
  // convert back using multplier if necessary
  // float num;
  // if( (multiplier != 1.0)
  //     && (type == Parameter::NUMBER) ) {
  //   num = (*(float*)value) / multiplier;
  //   return (void*)&num;
  // }
   
  return value;
}

// TODO VERIFY ALL TYPES
bool Parameter::parse(char *p) {
  // parse the strings into value


    //////////////////////////////////////
  if(type == Parameter::NUMBER) {
    double val;
    func("parsing number parameter");
    if( sscanf(p, "%le", &val) < 1 ) {
      error("error parsing value [%s] for parameter %s", p, name);
      return false;
    }
    func("parameter %s parsed to %g", p, val);
    set(&val);
    
    //////////////////////////////////////
  } else if(type == Parameter::BOOL) {
    bool val;
    func("parsing bool parameter");
    char *pp;
    for( pp=p; (*pp!='1') & (*pp!='0') ; pp++) {
      if(pp-p>128) {
	error("error parsing value [%s] for parameter %s", p, name);
	return false;
      }
    }
    if(*pp=='1') val = true;
    if(*pp=='0') val = false;
    func("parameter %s parsed to %s",
	 p, (val) ? "true" : "false" );
    set(&val);

    //////////////////////////////////////    
  } else if(type == Parameter::POSITION) {

    double val[2];
    
    if( sscanf(p, "%le %le", &val[0], &val[1]) < 1 ) {
      error("error parsing position [%s] for parameter %s", p, name);
      return false;
    }
    func("parameter %s parsed to %g %g",p, val[0], val[1]);
    set(&val);

    //////////////////////////////////////
  } else if(type == Parameter::COLOR) {
    
    double val[3];

    if( sscanf(p, "%le %le %le", &val[0], &val[1], &val[2]) < 1 ) {
      error("error parsing position [%s] for parameter %s", p, name);
      return false;
    }
    func("parameter %s parsed to %le %le %le",p, val[0], val[1], val[2]);
    set(&val);

    //////////////////////////////////////
  } else {
    error("attempt to set value for a parameter of unknown type: %u", type);
    return false;
  }

  return true;

}

