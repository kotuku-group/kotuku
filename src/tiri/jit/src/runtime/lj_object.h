// Native Kotuku object handling for LuaJIT.
// Copyright (C) 2026-2027 Paul Manias

#pragma once

#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_ir.h"
#include <kotuku/main.h>

extern GCobject * lj_object_new(lua_State *, OBJECTID, OBJECTPTR, class objMetaClass *, uint8_t);

// Pin a wrapper to its resolved object pointer at creation time.  Only call when Ptr is guaranteed alive at
// this instant (e.g. freshly resolved under a lock).

inline void lj_object_pin(GCobject *Obj, OBJECTPTR Ptr)
{
   Ptr->pinWeak();
   Obj->set_pinned(true);
   Obj->ptr = Ptr;
}

extern void lj_object_finalize(lua_State *, GCobject *);
extern void lj_object_free(global_State *, GCobject *);
extern int lj_object_pairs(lua_State *);
extern int lj_object_ipairs(lua_State *);

extern const std::string field_typename(const Field &);

// Fast path bytecode handlers for BC_OBGETF and BC_OBSETF.
// Ins points to the current instruction for inline caching (nullptr disables caching in JIT traces).

extern "C" void bc_object_getfield(lua_State *, GCobject *, GCstr *, TValue *, BCIns *);
extern "C" void bc_object_setfield(lua_State *, GCobject *, GCstr *, TValue *, BCIns *);

extern "C" int ir_object_field_type(GCobject *, GCstr *, int &, uint32_t &);
extern "C" int ir_object_field_type_write(GCobject *, GCstr *, int &, uint32_t &);

// JIT fast-path lock/unlock for weak-pinned objects with valid ptr.
// Guards in the trace ensure preconditions (alive, weak-pinned) are met.

extern "C" OBJECTPTR jit_object_lock(GCobject *);
extern "C" void jit_object_unlock(GCobject *);
extern "C" void jit_object_getstr(lua_State *, GCobject *, uint32_t, TValue *);
extern "C" void jit_object_getobj(lua_State *, GCobject *, uint32_t, TValue *);
