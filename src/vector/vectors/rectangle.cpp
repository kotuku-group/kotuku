/*********************************************************************************************************************

-CLASS-
VectorRectangle: Extends the Vector class with support for generating rectangles.

VectorRectangle extends the @Vector class with the ability to generate rectangular paths.

-END-

*********************************************************************************************************************/

struct RectangleGeometry {
   double x, y, width, height;
};

static RectangleGeometry get_rectangle_geometry(extVectorRectangle *Vector)
{
   const UnitAxis x { Vector->rX, Vector->rWidth, Vector->rXOffset, get_parent_width(Vector) };
   const UnitAxis y { Vector->rY, Vector->rHeight, Vector->rYOffset, get_parent_height(Vector) };
   return { x.fixed_pos(), y.fixed_pos(), x.fixed_size(), y.fixed_size() };
}

static ERR get_rectangle_offset(Unit &Value, const UnitAxis &Axis)
{
   double offset = 0;
   if (Axis.offset.defined()) offset = unit_to_fixed(Axis.offset, Axis.parent);
   else if (Axis.pos.defined() and Axis.size.defined()) offset = Axis.parent - (Axis.fixed_pos() + Axis.fixed_size());

   if (Value.scaled() and (Axis.parent != 0)) Value = Unit(offset / Axis.parent, FD_SCALED);
   else Value = Unit(offset);
   return ERR::Okay;
}

//********************************************************************************************************************

static void generate_rectangle(extVectorRectangle *Vector, agg::path_storage &Path)
{
   const auto [x, y, width, height] = get_rectangle_geometry(Vector);
   const double right = x + width;
   const double bottom = y + height;
   const auto &corners = Vector->rRound;
   bool rounded = Vector->rFullControl or corners[0].x.defined() or corners[0].y.defined();
   std::array<agg::point_d, 4> radii;

   if (rounded) {
      // An unspecified radius inherits the other axis.  Clamp the magnitudes before orientating the arcs
      // so that flipped dimensions retain the same corner order.

      const double half_width = std::abs(width) * 0.5;
      const double half_height = std::abs(height) * 0.5;
      const double diagonal = sqrt((width * width) + (height * height)) * INV_SQRT2;
      const unsigned count = Vector->rFullControl ? 4 : 1;

      for (unsigned i=0; i < count; i++) {
         double rx = unit_to_fixed(corners[i].x, diagonal);
         double ry = unit_to_fixed(corners[i].y, diagonal);
         if (std::isnan(rx)) rx = std::isnan(ry) ? 0 : ry;
         if (std::isnan(ry)) ry = rx;

         radii[i].x = std::copysign(std::clamp(rx, 0.0, half_width), width);
         radii[i].y = std::copysign(std::clamp(ry, 0.0, half_height), height);
      }

      if (not Vector->rFullControl) {
         if ((radii[0].x IS 0) or (radii[0].y IS 0)) rounded = false;
         else radii.fill(radii[0]);
      }
   }

   if (rounded) {
      const bool sweep = (width < 0) IS (height < 0);
      const auto &[tl, tr, br, bl] = radii;

      Path.move_to(x + tl.x, y);
      Path.line_to(right - tr.x, y);
      Path.arc_to(tr.x, tr.y, 0, 0, sweep, right, y + tr.y);
      Path.line_to(right, bottom - br.y);
      Path.arc_to(br.x, br.y, 0, 0, sweep, right - br.x, bottom);
      Path.line_to(x + bl.x, bottom);
      Path.arc_to(bl.x, bl.y, 0, 0, sweep, x, bottom - bl.y);
      Path.line_to(x, y + tl.y);
      Path.arc_to(tl.x, tl.y, 0, 0, sweep, x + tl.x, y);
   }
   else {
      Path.move_to(x, y);
      Path.line_to(right, y);
      Path.line_to(right, bottom);
      Path.line_to(x, bottom);
   }
   Path.close_polygon();

   // SVG keeps the bounding box of a rectangle with a missing dimension but does not draw it.

   Vector->Bounds = { x, y, right, bottom };
   Vector->ValidState = (width != 0) and (height != 0);
}

/*********************************************************************************************************************
-ACTION-
Move: Moves the vector to a new position.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_Move(extVectorRectangle *Self, struct acMove *Args)
{
   if (not Args) return ERR::NullArgs;

   if ((not Self->rX.defined()) or (not Self->rY.defined())) {
      const auto geometry = get_rectangle_geometry(Self);
      if (not Self->rX.defined()) Self->rX = geometry.x;
      if (not Self->rY.defined()) Self->rY = geometry.y;
   }

   move_unit_delta(Self->rX, get_parent_width(Self), Args->DeltaX);
   move_unit_delta(Self->rY, get_parent_height(Self), Args->DeltaY);
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
MoveToPoint: Moves the vector to a new fixed position.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_MoveToPoint(extVectorRectangle *Self, struct acMoveToPoint *Args)
{
   return move_unit_point(Self, Self->rX, Self->rY, Args);
}

/*********************************************************************************************************************
-ACTION-
Resize: Changes the rectangle dimensions.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_Resize(extVectorRectangle *Self, struct acResize *Args)
{
   if (not Args) return ERR::NullArgs;

   Self->rWidth = Unit(Args->Width);
   Self->rHeight = Unit(Args->Height);
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Height: The height of the rectangle.  Can be expressed as a fixed or scaled coordinate.

The height of the rectangle is defined here as either a fixed or scaled value.  Negative values are permitted (this
will flip the rectangle on the vertical axis).

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_Height(extVectorRectangle *Self, Unit &Value)
{
   if (Self->rHeight.defined()) Value= Self->rHeight;
   else Value = Unit(get_rectangle_geometry(Self).height);
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_Height(extVectorRectangle *Self, Unit &Value)
{
   Self->rHeight = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Corners: Precisely controls rounded corner positioning.

Set the Corners field if all four corners of the rectangle need to be precisely controlled.  Four X,Y sizing
pairs must be provided in sequence, with the first describing the top-left corner and proceeding in clockwise fashion.
Each pair of values is equivalent to a #CornerX,#CornerY definition for that corner only.  A corner with a zero radius
is square.

Values can be fixed or scaled.  A scaled value is relative to the diagonal of the rectangle, as for #CornerX.  In Tiri,
numbers are fixed values and strings such as `'10%'` are scaled, for example
`rect.corners = { 0, 0, 0, 0, 6, 6, 0, 0 }` rounds the bottom-right corner only.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_Corners(extVectorRectangle *Self, std::span<Unit> &Array)
{
   Array = std::span<Unit>((Unit *)Self->rRound.data(), 8);
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_Corners(extVectorRectangle *Self, std::span<const Unit> &Array)
{
   if (Array.size() IS 8) {
      for (unsigned i=0; i < 4; i++) {
         Self->rRound[i].x = Array[i * 2];
         Self->rRound[i].y = Array[(i * 2) + 1];
      }

      Self->rFullControl = true;
      reset_path(Self);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************

-FIELD-
CornerX: Specifies the size of rounded corners on the horizontal axis.
Range: [0,1000]

The corners of a rectangle can be rounded by setting the CornerX and CornerY values.  Each value is interpreted as a
radius along the relevant axis.  A value of zero (the default) turns off this feature.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_CornerX(extVectorRectangle *Self, Unit &Value)
{
   Value = Self->rRound[0].x;
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_CornerX(extVectorRectangle *Self, Unit &Value)
{
   if ((Value < 0) or (Value > 1000)) return ERR::OutOfRange;

   Self->rRound[0].x = Self->rRound[1].x = Self->rRound[2].x = Self->rRound[3].x = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
CornerY: Specifies the size of rounded corners on the vertical axis.
Range: [0,1000]

The corners of a rectangle can be rounded by setting the CornerX and CornerY values.  Each value is interpreted as a
radius along the relevant axis.  A value of zero (the default) turns off this feature.

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_CornerY(extVectorRectangle *Self, Unit &Value)
{
   Value = Self->rRound[0].y;
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_CornerY(extVectorRectangle *Self, Unit &Value)
{
   if ((Value < 0) or (Value > 1000)) return ERR::OutOfRange;
   Self->rRound[0].y = Self->rRound[1].y = Self->rRound[2].y = Self->rRound[3].y = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
X: The left-side of the rectangle.  Can be expressed as a fixed or scaled coordinate.
-END-

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_X(extVectorRectangle *Self, Unit &Value)
{
   if (Self->rX.defined()) Value = Self->rX;
   else Value = Unit(get_rectangle_geometry(Self).x);
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_X(extVectorRectangle *Self, Unit &Value)
{
   Self->rX = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XOffset: The right-side of the rectangle, expressed as a fixed or scaled offset value.
-END-

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_XOffset(extVectorRectangle *Self, Unit &Value)
{
   return get_rectangle_offset(Value, { Self->rX, Self->rWidth, Self->rXOffset, get_parent_width(Self) });
}

static ERR VECTORRECTANGLE_SET_XOffset(extVectorRectangle *Self, Unit &Value)
{
   Self->rXOffset = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Width: The width of the rectangle.  Can be expressed as a fixed or scaled coordinate.

The width of the rectangle is defined here as either a fixed or scaled value.  Negative values are permitted (this
will flip the rectangle on the horizontal axis).

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_Width(extVectorRectangle *Self, Unit &Value)
{
   if (Self->rWidth.defined()) Value = Self->rWidth;
   else Value = Unit(get_rectangle_geometry(Self).width);
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_Width(extVectorRectangle *Self, Unit &Value)
{
   Self->rWidth = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Y: The top of the rectangle.  Can be expressed as a fixed or scaled coordinate.
-END-

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_Y(extVectorRectangle *Self, Unit &Value)
{
   if (Self->rY.defined()) Value = Unit(Self->rY);
   else Value = Unit(get_rectangle_geometry(Self).y);
   return ERR::Okay;
}

static ERR VECTORRECTANGLE_SET_Y(extVectorRectangle *Self, Unit &Value)
{
   Self->rY = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
YOffset: The bottom of the rectangle, expressed as a fixed or scaled offset value.
-END-

*********************************************************************************************************************/

static ERR VECTORRECTANGLE_GET_YOffset(extVectorRectangle *Self, Unit &Value)
{
   return get_rectangle_offset(Value, { Self->rY, Self->rHeight, Self->rYOffset, get_parent_height(Self) });
}

static ERR VECTORRECTANGLE_SET_YOffset(extVectorRectangle *Self, Unit &Value)
{
   Self->rYOffset = Value;
   reset_path(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

extVectorRectangle::extVectorRectangle(objMetaClass *ClassPtr, OBJECTID ObjectID) : extVector(ClassPtr, ObjectID) {
   GeneratePath = (void (*)(extVector *, agg::path_storage &))&generate_rectangle;
}

//********************************************************************************************************************

#include "rectangle_def.cpp"

static const FieldArray clRectangleFields[] = {
   { "Corners",    FDF_VIRTUAL|FDF_UNIT|FDF_ARRAY|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_Corners, VECTORRECTANGLE_SET_Corners },
   { "CornerX",    FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_CornerX, VECTORRECTANGLE_SET_CornerX },
   { "CornerY",    FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_CornerY, VECTORRECTANGLE_SET_CornerY },
   { "X",          FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_X, VECTORRECTANGLE_SET_X },
   { "Y",          FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_Y, VECTORRECTANGLE_SET_Y },
   { "XOffset",    FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW, VECTORRECTANGLE_GET_XOffset, VECTORRECTANGLE_SET_XOffset },
   { "YOffset",    FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW, VECTORRECTANGLE_GET_YOffset, VECTORRECTANGLE_SET_YOffset },
   { "Width",      FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_Width, VECTORRECTANGLE_SET_Width },
   { "Height",     FDF_VIRTUAL|FD_UNIT|FDF_SCALED|FDF_RW|FDF_PURE, VECTORRECTANGLE_GET_Height, VECTORRECTANGLE_SET_Height },
   END_FIELD
};

static ERR init_rectangle(void)
{
   clVectorRectangle = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTOR),
      fl::ClassID(CLASSID::VECTORRECTANGLE),
      fl::Name("VectorRectangle"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorRectangleActions),
      fl::Fields(clRectangleFields),
      fl::Size(sizeof(extVectorRectangle)),
      fl::Path(MOD_PATH));

   return clVectorRectangle ? ERR::Okay : ERR::AddClass;
}
