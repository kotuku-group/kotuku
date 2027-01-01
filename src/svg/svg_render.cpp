// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

// Keep the private Vector layouts separate from the SVG parser and its own geometry helpers.

#define KOTUKU_VECTOR_CLIENT
#include "../vector/vector.h"

std::vector<std::pair<size_t, double>> & text_relative_offsets(objVectorText &Text, bool Horizontal)
{
   auto &layout = (extVectorTextBase &)Text;
   return Horizontal ? layout.txRelativeDX : layout.txRelativeDY;
}

//********************************************************************************************************************

// Follow the same filter passes and paint layers as the renderer.  Enter a SourceFX branch at its referenced
// vector, bypassing the hidden parent used to store definitions.  A branch can also be reached with a different
// inherited visibility or as mask geometry, where only fill patterns are sampled.

bool svg_uses_dynamic_filter(objVector *Root, const std::set<OBJECTID> &Dynamic)
{
   struct branch {
      OBJECTID ID;
      bool Visible = true;
      bool Mask = false;
   };

   std::unordered_set<OBJECTID> visited[2][2];
   std::unordered_map<OBJECTID, bool> reads_source;
   std::vector<branch> pending { { Root->UID } };
   auto add_pattern = [&](const extPainter &Paint) {
      if (auto pattern = Paint.Pattern; pattern and pattern->Viewport and (pattern->Opacity > 0)) {
         pending.push_back({ pattern->Viewport->UID });
      }
   };

   while (not pending.empty()) {
      const auto [id, inherited, mask] = pending.back();
      pending.pop_back();
      if (not visited[inherited][mask].insert(id).second) continue;
      ScopedObjectLock<extVector> vector(id);
      if (not vector.granted() or ((vector->Flags & VF::DISPLAY_NONE) != VF::NIL)) continue;
      if (vector->Opacity <= 0) continue;
      const bool visible = (vector->Visibility IS VIS::INHERIT) ? inherited : (vector->Visibility IS VIS::VISIBLE);
      if (not visible and not mask and not vector->traverse_when_hidden()) continue;

      // A generator can produce visible pixels even when its client's fill is transparent.  Follow
      // the chain backwards until a pass replaces its input, visiting each filter's fragment sources only once.

      bool reads_paint = true;
      for (size_t i = mask ? 0 : vector->filter_count(); i and reads_paint; --i) {
         auto filter = vector->filter_at(i - 1);
         if (auto it = reads_source.find(filter->UID); it != reads_source.end()) {
            reads_paint = it->second;
            continue;
         }

         ScopedObjectAccess access(filter);
         if (not access.granted() or not filter->Interface) continue;
         filter_dependencies dependencies;
         if (filter->Interface->dependencies(filter, dependencies) != ERR::Okay) continue;
         if (dependencies.Dynamic and Dynamic.contains(filter->UID)) return true;
         for (auto source : dependencies.Sources) pending.push_back({ source });
         reads_paint = dependencies.ReadsSource;
         reads_source.emplace(filter->UID, reads_paint);
      }

      if (not mask) {
         if (auto clip = vector->ClipMask; clip and not clip->terminating() and clip->Viewport and
             ((clip->Flags & VCLF::APPLY_FILLS) != VCLF::NIL)) {
            for (auto child = clip->Viewport->Child; child; child = child->Next) {
               pending.push_back({ child->UID, true, true });
            }
         }
      }

      if (not reads_paint) continue;
      for (auto child = vector->Child; child; child = child->Next) {
         pending.push_back({ child->UID, visible, mask });
      }

      const bool viewport = vector->classID() IS CLASSID::VECTORVIEWPORT;
      if (visible and (vector->GeneratePath or viewport) and (vector->FillOpacity > 0)) {
         add_pattern(vector->Fill);
         if (vector->ExtFill) {
            for (const auto &paint : *vector->ExtFill) add_pattern(paint);
         }
      }
      if (visible and not mask and vector->GeneratePath and not viewport and vector->Stroked and
          (vector->StrokeOpacity > 0)) {
         add_pattern(vector->Stroke);
      }
   }
   return false;
}

//********************************************************************************************************************
// Returns the reason that a filter could not be drawn for one of its clients, or Okay.

ERR filter_draw_error(OBJECTID FilterID)
{
   ScopedObjectLock<extVectorFilter> filter(FilterID);
   if (not filter.granted()) return ERR::Okay;
   std::erase_if(filter->DrawErrors, [](const auto &Entry) { return CheckResourceExists(Entry.first) != ERR::Okay; });
   return filter->DrawErrors.empty() ? ERR::Okay : filter->DrawErrors.begin()->second;
}

//********************************************************************************************************************

bool svg_effect_uses_time(objVectorFilter *Filter, const objFilterEffect *Effect)
{
   auto filter = (extVectorFilter *)Filter;
   return filter->Interface and filter->Interface->effect_uses_time((const extFilterEffect *)Effect);
}

//********************************************************************************************************************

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
