// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later

// Keep the private Vector layouts separate from the SVG parser and its own geometry helpers.

#define KOTUKU_VECTOR_CLIENT
#include "../vector/vector.h"

bool svg_filter_hdr(objVectorFilter *Filter)
{
   auto filter = (extVectorFilter *)Filter;
   return filter->Interface and filter->Interface->has_hdr_output(filter);
}

//********************************************************************************************************************

ERR draw_svg_scene_hdr(objVectorScene *Scene, hdr_target &Target)
{
   auto scene = (extVectorScene *)Scene;
   filter_capture capture { .HDRTarget = &Target };
   auto previous = std::exchange(scene->FilterCapture, &capture);
   auto bitmap = std::exchange(scene->Bitmap, nullptr);
   auto error = acDraw(scene);
   scene->Bitmap = bitmap;
   scene->FilterCapture = previous;
   return error IS ERR::Okay ? capture.Error : error;
}
