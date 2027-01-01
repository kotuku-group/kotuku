// Filter region and primitive geometry.

//********************************************************************************************************************

ERR filter_origin_ref::set_target(extFilterEffect *Effect, objVector *Value)
{
   if (Value) {
      if (Value->Class->BaseClassID != CLASSID::VECTOR) return ERR::WrongClass;
      if (Value->collecting()) return ERR::MarkedForDeletion;
   }
   if ((Target IS Value) and TargetName.empty()) return ERR::Okay;

   if (Value) Value->pinWeak();
   if (Target) Target->unpinWeak();
   Target = Value;
   TargetName.clear();
   if (Effect->Filter) Effect->Filter->GraphRevision++;
   effect_modified(Effect);
   return ERR::Okay;
}

//********************************************************************************************************************

ERR filter_origin_ref::set_name(extFilterEffect *Effect, std::string_view Name)
{
   if (Name.starts_with('#')) Name.remove_prefix(1);
   if ((Name IS TargetName) and (not Name.empty() or (not Target))) return ERR::Okay;

   if (Target) Target->unpinWeak();
   Target = nullptr;
   TargetName = Name;
   if (Effect->Filter) Effect->Filter->GraphRevision++;
   effect_modified(Effect);
   return ERR::Okay;
}

//********************************************************************************************************************
// Keep a forward reference intact even if its definition has not been created.  For direct references, use the
// first name in lexical order, as SourceFX does.

ERR filter_origin_ref::write_xml(const extFilterEffect &Effect, filter_xml_element &Element) const
{
   validate_object_link(Target);
   std::string_view name = TargetName;
   if (name.empty()) {
      if (not Target) return ERR::Okay;
      if ((not Effect.Filter) or (not Effect.Filter->Scene)) return ERR::NoSupport;
      for (const auto &[id, def] : Effect.Filter->Scene->Defs) {
         if ((def IS Target) and (not id.empty()) and (name.empty() or (id < name))) name = id;
      }
      if (name.empty()) return ERR::NoSupport;
   }
   Element.attribute("originRef", "#" + std::string(name));
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolve before the planner shifts the origin for local rendering or scales an individual step.  An enclosing
// capture can already be on a different grid, so map the scene point to that grid before undoing ToScene.

static bool resolve_origin_ref(const filter_origin_ref &Ref, const filter_render_context &Render,
   agg::point_d &ClientPoint, bool &External)
{
   validate_object_link(Ref.Target);
   auto client = Render.ClientVector;
   if ((not client) or (not client->Scene) or (not Render.Services) or (not Render.Services->resolve_vector_point)) {
      return false;
   }

   if ((not Ref.Target) and (not Ref.TargetName.empty())) {
      OBJECTPTR def;
      if ((client->Scene->findDef(Ref.TargetName, &def) != ERR::Okay) or
          (def->Class->BaseClassID != CLASSID::VECTOR) or def->collecting()) return false;
      def->pinWeak();
      Ref.Target = (objVector *)def;
   }

   auto target = (extVector *)Ref.Target;
   if (not target) return false;
   SharedObjectAccess access(target);
   if ((not access.granted()) or (target->Scene != client->Scene)) return false;
   if (not Render.Services->resolve_vector_point(target, Ref.X, Ref.Y, ClientPoint)) return false;

   auto inverse = Render.ToScene;
   if (not invert_filter_transform(inverse)) return false;
   Render.SceneToDevice.transform(&ClientPoint.x, &ClientPoint.y);
   inverse.transform(&ClientPoint.x, &ClientPoint.y);
   if ((not std::isfinite(ClientPoint.x)) or (not std::isfinite(ClientPoint.y))) return false;

   // The client's own revision cannot report motion on another branch.
   auto node = target;
   while (node and (node != client)) node = get_parent(node);
   External = not node;
   return true;
}

//********************************************************************************************************************
// Use the ordinary primitive coordinates when there is no live anchor.  Percentages refer to the filter region.

std::optional<agg::point_d> filter_step::pivot(const filter_render_context &Render) const
{
   if (Pivot) return Pivot;
   const auto &origin = *Operation.Origin;
   const auto &region = Render.FilterRegion;
   const auto &bounds = Render.ClientBounds;
   const bool box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   if (box and ((not origin.X.scaled()) or (not origin.Y.scaled())) and (not bounds.valid())) return {};

   auto resolve = [box](const Unit &Value, double Start, double Size, double BoundsStart, double BoundsSize) {
      if (Value.scaled()) return Start + Value.Value * Size;
      return box ? BoundsStart + Value.Value * BoundsSize : Value.Value;
   };
   return agg::point_d { resolve(origin.X, region.left, region.width(), bounds.left, bounds.width()),
      resolve(origin.Y, region.top, region.height(), bounds.top, bounds.height()) };
}

//********************************************************************************************************************
// Compute a bounding box region when the AspectRatio is NONE.  The region extends from the bounds by distances
// measured against the normalised diagonal, so that the margin around the content is the same on every side for any
// shape.  The default region of (-10%, -10%, 120%, 120%) adds 10% of the diagonal to each side.

static TClipRectangle<double> diagonal_region(const extVectorFilter *Self, double Left, double Top, double Width,
   double Height)
{
   double diag = filter_render_context::normalised_diagonal(Width, Height);
   double x = Self->X.defined() ? double(Self->X) : 0.0;
   double y = Self->Y.defined() ? double(Self->Y) : 0.0;
   double width  = std::max(0.0, Width + (((Self->Width.defined() ? double(Self->Width) : 1.0) - 1.0) * diag));
   double height = std::max(0.0, Height + (((Self->Height.defined() ? double(Self->Height) : 1.0) - 1.0) * diag));
   double left = Left + (x * diag);
   double top  = Top + (y * diag);
   return { left, top, left + width, top + height };
}

//********************************************************************************************************************
// Bounding box filter lengths use the dimensions of Bounds, with optional diagonal margins.

TClipRectangle<double> box_filter_region(const extVectorFilter *Self, const TClipRectangle<double> &Bounds)
{
   const double bound_width = Bounds.width(), bound_height = Bounds.height();
   if (Self->AspectRatio IS VFA::NONE) {
      const auto region = diagonal_region(Self, Bounds.left, Bounds.top, bound_width, bound_height);
      const double left = std::round(region.left), top = std::round(region.top);
      return { left, top, left + std::round(region.width()), top + std::round(region.height()) };
   }

   const double left = std::round(Bounds.left + (Self->X.defined() ? Self->X * bound_width : 0.0));
   const double top = std::round(Bounds.top + (Self->Y.defined() ? Self->Y * bound_height : 0.0));
   const double width = std::round(Self->Width.defined() ? Self->Width * bound_width : bound_width);
   const double height = std::round(Self->Height.defined() ? Self->Height * bound_height : bound_height);
   return { left, top, left + width, top + height };
}

//********************************************************************************************************************
// Resolves a filter length.  Scaled values are relative to Reference, and undefined values return Default.

double filter_length(const Unit &Length, double Reference, double Default)
{
   if (Length.scaled()) return Length * Reference;
   return Length.defined() ? double(Length) : Default;
}

//********************************************************************************************************************
// Computes the client transforms, the bounds of the client subtree and the filter region for the current draw.
// Returns ERR::NothingDone if the client or its viewport is degenerate and nothing needs to be drawn.
//
// An off-scene draw has an identity transform, and its output area serves as the viewport, the container and the
// client bounds.

ERR prepare_filter_geometry(extVectorFilter *Self, filter_chain_bounds *Chain)
{
   auto &render = *Self->Render;

   if (const auto viewport = render.ClientViewport) {
      const bool target_viewport = render.ClientVector and
         (render.ClientVector->classID() IS CLASSID::VECTORVIEWPORT) and
         ((viewport->Scene->Compliance IS VSC::NONE) or
          (Self->Scene and (Self->Scene->Compliance IS VSC::NONE)));

      if (target_viewport) {
         auto target = (extVectorViewport *)render.ClientVector;
         // A viewport's Transform maps [0, vpFixedWidth] x [0, vpFixedHeight] into scene space (excluding its own
         // viewBox), so resolving scaled userSpaceOnUse lengths against its own fixed dimensions matches its origin
         // and lets margins such as -20%..120% overflow symmetrically for glows and shadows.
         if ((viewport->vpFixedWidth < 1) or (viewport->vpFixedHeight < 1)) return ERR::NothingDone;
         render.ClientViewport  = target;
         render.ContainerWidth  = render.ViewportWidth  = target->vpFixedWidth;
         render.ContainerHeight = render.ViewportHeight = target->vpFixedHeight;
      }
      else {
         render.ContainerWidth  = viewport->vpFixedWidth;
         render.ContainerHeight = viewport->vpFixedHeight;
         render.ViewportWidth   = viewport_coordinate_width(viewport);
         render.ViewportHeight  = viewport_coordinate_height(viewport);
      }
   }
   else {
      render.ContainerWidth = render.ViewportWidth = render.PageWidth;
      render.ContainerHeight = render.ViewportHeight = render.PageHeight;
   }

   render.FilterUnits    = Self->Units;
   render.PrimitiveUnits = Self->PrimitiveUnits;
   render.AspectRatio    = Self->AspectRatio;

   if ((not std::isfinite(render.ContainerWidth)) or (not std::isfinite(render.ContainerHeight)) or
       (not std::isfinite(render.ViewportWidth)) or (not std::isfinite(render.ViewportHeight))) {
      return ERR::InvalidValue;
   }

   const bool target_is_viewport = render.ClientVector and
      (render.ClientViewport IS (const extVectorViewport *)render.ClientVector);
   if (target_is_viewport) {
      if ((render.ContainerWidth <= 0) or (render.ContainerHeight <= 0)) return ERR::NothingDone;
   }
   else if ((render.ContainerWidth < 1) or (render.ContainerHeight < 1)) return ERR::NothingDone;

   for (const auto &length : { Self->X, Self->Y, Self->Width, Self->Height }) {
      if (length.defined() and (not std::isfinite(double(length)))) return ERR::InvalidValue;
   }

   TClipRectangle<double> bounds;
   if (const auto client = render.ClientVector) {
      render.ToScene = render.client_transform() * render.SceneToDevice;
      auto inverse = render.ToScene;
      if (not invert_filter_transform(inverse)) {
         // A finite transform can collapse a client to zero area during a zoom animation.

         if (finite_transform(render.ToScene) and (render.ToScene.determinant() IS 0.0)) return ERR::NothingDone;
         return ERR::InvalidValue;
      }

      const TClipRectangle<double> initial_bounds { std::numeric_limits<double>::max(),
         std::numeric_limits<double>::max(), 0, 0 };
      if (Chain and Chain->Client) bounds = *Chain->Client;
      else {
         bounds = initial_bounds;
         render.Services->calc_local_boundary(client, bounds);
         const auto origin = render.client_origin();
         bounds.left   += origin.x;
         bounds.top    += origin.y;
         bounds.right  += origin.x;
         bounds.bottom += origin.y;
      }

      if ((Self->GraphRevision != render.Revision) or Self->collecting() or client->collecting()) {
         return ERR::InvalidState;
      }

      if (not finite_region(bounds)) return ERR::InvalidValue;

      // A pathless client has no content dimensions.  Its processing rectangle can still fall back to the viewport.

      if ((bounds.right < bounds.left) or (bounds.bottom < bounds.top)) bounds = { 0.0 };
      if (Chain) Chain->Client = bounds;
      render.ClientBounds = bounds;
      // Text has no children to measure and its Bounds omit the descent.
      render.ClientPathBounds = (client->classID() IS CLASSID::VECTORTEXT) ? bounds : client->Bounds;

      if ((render.FilterUnits IS VUNIT::BOUNDING_BOX) and (render.AspectRatio != VFA::NONE)) {
         if (Chain and Chain->Scene) render.SceneBounds = *Chain->Scene;
         else {
            render.SceneBounds = initial_bounds;
            render.Services->calc_full_boundary(client, render.SceneBounds, false, true, false);
            render.SceneBounds = render.device_bounds(render.SceneBounds);
            if (Chain) Chain->Scene = render.SceneBounds;
         }
      }
   }
   else {
      render.ToScene = agg::trans_affine();
      bounds = { 0, 0, double(render.PageWidth), double(render.PageHeight) };
      render.ClientBounds = render.ClientPathBounds = render.SceneBounds = bounds;
   }

   render.BoundWidth = std::round(bounds.width());
   render.BoundHeight = std::round(bounds.height());

   if (render.FilterUnits IS VUNIT::BOUNDING_BOX) {
      const double bound_x = std::round(bounds.left), bound_y = std::round(bounds.top);
      render.FilterRegion = box_filter_region(Self, { bound_x, bound_y,
         bound_x + render.BoundWidth, bound_y + render.BoundHeight });
   }
   else {
      // Resolve percentages in the same user space as primitive subregions.  The fixed size of a pattern tile
      // already includes its display scale, which ToScene applies when mapping the region to pixels.

      const double x = std::round(filter_length(Self->X, render.ViewportWidth, 0));
      const double y = std::round(filter_length(Self->Y, render.ViewportHeight, 0));
      const double width = filter_length(Self->Width, render.ViewportWidth, render.ViewportWidth);
      const double height = filter_length(Self->Height, render.ViewportHeight, render.ViewportHeight);

      // Reject empty device extents before padding or a preceding pass can enlarge the region.  Keep fractional
      // absolute lengths for primitive geometry.

      if ((std::round(width) <= 0) or (std::round(height) <= 0)) return ERR::NothingDone;
      render.FilterRegion = { x, y, x + (Self->Width.scaled() ? std::round(width) : width),
         y + (Self->Height.scaled() ? std::round(height) : height) };
   }

   // Resolve primitive percentages against the original client bounds, even when the filter extends past them.

   const bool extend = Self->Scene and (Self->Scene->Compliance IS VSC::NONE);
   if (extend and render.ChainSource and render.ChainSource->Bounds.valid() and
       (render.ClientVector->Scene->Compliance IS VSC::NONE) and
       render.Plan.standard_source(VSF::GRAPHIC).Consumers) {
      // SourceAlpha also holds a consumer on SourceGraphic.  Background-only passes keep their own region.
      const auto &bounds = render.ChainSource->Bounds;
      TClipRectangle<double> source { double(bounds.left), double(bounds.top),
         double(bounds.right), double(bounds.bottom) };
      auto inverse = render.ToScene;
      if ((not invert_filter_transform(inverse)) or (not transform_filter_region(source, inverse))) {
         return ERR::InvalidValue;
      }
      render.FilterRegion.expanding(source);
      render.Padded = true;
   }

   if (extend and
      ((Self->PadTop > 0) or (Self->PadRight > 0) or (Self->PadBottom > 0) or (Self->PadLeft > 0))) {
      render.Padded = true;
      render.FilterRegion.left   -= Self->PadLeft;
      render.FilterRegion.top    -= Self->PadTop;
      render.FilterRegion.right  += Self->PadRight;
      render.FilterRegion.bottom += Self->PadBottom;
   }

   for (auto &step : render.Plan.Steps) {
      auto origin = step.Operation.Origin;
      if (not origin) continue;
      step.Pivot.reset();
      step.Operation.ContentKeyed = false;
      if (not origin->configured()) continue;

      agg::point_d point;
      if (resolve_origin_ref(*origin, render, point, step.Operation.ContentKeyed)) step.Pivot = point;
   }

   return finite_region(render.FilterRegion) ? ERR::Okay : ERR::InvalidValue;
}
