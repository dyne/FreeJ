/*  FreeJ
 *  (c) Copyright 2001-2010 Denis Roio <jaromil@dyne.org>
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
 */

/* @file plugger.h
   @brief Plugin Filter dispatcher header
*/

#ifndef __plugger_h__
#define __plugger_h__

#include <string.h>

#include <jutils.h>
#include <filter.h>
#include <memory>
#include <string>
#include <vector>

template <class T> class Linklist;

class Context;

/**
   This class implements the object storing all available filter
   instances and dispatching them for FreeJ operations.
   
   It reads thru paths ($(prefix)/lib/freej and ~/.freej) looking for
   valid plugins and creates instances of them which are ready to be
   returned upon request to the host application of FreeJ controllers.

   @brief Collects DLO plugins that can be used as Effect or Layer
*/
class Plugger {
 public:
  Plugger(); ///< Plugger onstructor
  ~Plugger(); ///< Plugger destructor

  /**
     Tell the Plugger to read again thru configured paths and updates
     the plugin table.
     @param env the context environment where to save found plugins
     @param type the type name of the plugins to look for (ie. "filters")
     @return number of valid plugins found
  */
  int refresh(Context *env);
  // Headless inspection preserves all registrations, including duplicate names.
  std::vector<std::pair<std::string,std::shared_ptr<Filter>>> catalog();
  // Multi-input prototypes never enter Context's unary filter/generator lists.
  std::vector<std::pair<std::string,std::shared_ptr<Filter>>> mixers();
  std::string registration_failure(const std::string &identity) const;



 private:

  friend struct PluggerTestAccess;
#ifdef FREEJ_FREI0R_BUNDLED
  bool register_builtin(Context *, const struct f0r_plugin_descriptor *);
#endif
  Plugger(const Plugger &) = delete;
  Plugger &operator=(const Plugger &) = delete;
  void addsearchdir(const char *dir);
  struct State;
  State *state;
};

#endif
