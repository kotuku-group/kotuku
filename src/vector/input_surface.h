#pragma once

#include <kotuku/modules/vector.h>

// A live viewport pattern contributes its hit regions to the scene drawing it.  Use the owning scene's surface
// for input without registering the pattern as a second surface renderer.

inline OBJECTID vector_input_surface(const objVectorScene *Scene)
{
   if (not Scene) return 0;
   if (Scene->SurfaceID) return Scene->SurfaceID;

   auto pattern = Scene->Owner;
   if (not pattern or (pattern->classID() != CLASSID::VECTORPATTERN)) return 0;
   auto owner = pattern->Owner;
   if (not owner or (owner->classID() != CLASSID::VECTORSCENE)) return 0;
   return ((objVectorScene *)owner)->SurfaceID;
}
