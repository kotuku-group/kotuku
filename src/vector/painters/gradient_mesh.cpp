/*********************************************************************************************************************

-CLASS-
GradientMesh: Bilinear Coons patch mesh gradient paint server.

GradientMesh interpolates colour across a grid of curved patches.  Each patch is bounded by four cubic Bezier edges
and carries one colour at each corner.  Rendering tessellates the patches into Gouraud triangles, so colour follows
the patch geometry rather than a one-dimensional colour ramp.  Corner colours are blended bilinearly by default;
setting #Mode to `BICUBIC` selects smooth bicubic colour interpolation across the patch grid instead.

The inherited colour-ramp fields `Stops`, `ColourMap`, `SpreadMethod` and `Colour` are not supported by this class.
Patch geometry and corner colours are supplied through #Patches.

When a mesh is exported to SVG, valid #Rows and #Columns metadata is preserved through the standard shared-edge
`meshrow` syntax.  A mesh without valid row metadata (e.g. a non-rectangular grid) is flattened to a single row on
export; every patch survives intact, with patches that do not share an edge with their predecessor written as
independent patches, but the original row structure is not retained.

-END-

TODO:
- Add tensor-product patch geometry (the four internal control points from PDF type 7 shadings).
- Add a richer structured authoring API once mesh patch editing needs per-edge or per-corner mutation without
  replacing the full #Patches array.

*********************************************************************************************************************/

static void invalidate_mesh(extGradientMesh *Self) noexcept
{
   Self->MeshTriangles.Valid = false;
   if (Self->initialised()) Self->modified();
}

static ERR set_mesh_dimension(extGradientMesh *Self, int Value, int MeshGradient::*Dimension,
   int MeshGradient::*Other) noexcept
{
   if (Value <= 0) return kt::Log().warning(ERR::InvalidValue);
   if (not Self->Mesh) Self->Mesh = std::make_unique<MeshGradient>();

   auto &mesh = *Self->Mesh;
   if (not mesh.patches.empty()) {
      const int count = int(mesh.patches.size());
      if ((count % Value) != 0) return kt::Log().warning(ERR::InvalidValue);
      mesh.*Other = count / Value;
   }

   mesh.*Dimension = Value;
   invalidate_mesh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Columns: The number of columns represented by the flat Patches array.
Range: [1,)

Columns stores the column count for the mesh grid while #Patches remains a flat row-major array.  The row and column
counts must multiply to the number of patch records when both dimensions and patches are present.  Reading this field
returns zero when no mesh has been defined.

-END-
*********************************************************************************************************************/

static ERR GRADIENTMESH_GET_Columns(extGradientMesh *Self, int &Value)
{
   Value = (Self->Mesh) ? Self->Mesh->cols : 0;
   return ERR::Okay;
}

static ERR GRADIENTMESH_SET_Columns(extGradientMesh *Self, int Value)
{
   return set_mesh_dimension(Self, Value, &MeshGradient::cols, &MeshGradient::rows);
}

/*********************************************************************************************************************

-FIELD-
Patches: Defines the Coons patches for a mesh gradient.

The Patches array defines one or more bilinear Coons patches.  Each !MeshPatchRecord contains four cubic Bezier
edges in clockwise order (`Top`, `Right`, `Bottom`, `Left`) plus the top-left, top-right, bottom-right and bottom-left
corner colours.

The coordinate system for patch positions is determined by @Gradient.Units.  Under `BOUNDING_BOX`, normalised patch
coordinates in the range `0 - 1.0` are scaled into the target path's bounds.  Under `USERSPACE`, positions are taken
directly in the viewport's coordinate system.

Assigning an empty array clears the mesh entirely, including the #Rows and #Columns metadata.

The C++ getter returns a read-only view of the patch records.  Keep the gradient locked while using the view.
Assigning #Patches invalidates the view.

-END-
*********************************************************************************************************************/

static ERR GRADIENTMESH_GET_Patches(extGradientMesh *Self, std::span<const MeshPatchRecord> &Array)
{
   if (Self->Mesh) Array = Self->Mesh->patches;
   else Array = {};
   return ERR::Okay;
}

static ERR GRADIENTMESH_SET_Patches(extGradientMesh *Self, std::span<const MeshPatchRecord> &Array)
{
   if ((not Array.data()) or Array.empty()) { // An empty array clears the mesh entirely.
      if (Self->Mesh) {
         Self->Mesh->patches.clear();
         Self->Mesh->rows = 0;
         Self->Mesh->cols = 0;
         invalidate_mesh(Self);
      }
      return ERR::Okay;
   }

   if (not Self->Mesh) Self->Mesh = std::make_unique<MeshGradient>();

   int rows = Self->Mesh->rows;
   int columns = Self->Mesh->cols;
   const int patch_count = int(Array.size());

   if ((rows > 0) and (columns > 0) and ((rows * columns) IS patch_count)) {
      // Existing row metadata remains valid.
   }
   else if ((rows > 0) and ((patch_count % rows) IS 0)) {
      columns = patch_count / rows;
   }
   else if ((columns > 0) and ((patch_count % columns) IS 0)) {
      rows = patch_count / columns;
   }
   else {
      rows = 1;
      columns = patch_count;
   }

   Self->Mesh->rows = rows;
   Self->Mesh->cols = columns;
   assign_gradient_records(Self->Mesh->patches, Array);

   invalidate_mesh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Rows: The number of rows represented by the flat Patches array.
Range: [1,)

Rows stores the row count for the mesh grid while #Patches remains a flat row-major array.  When valid row and column
metadata is supplied, SVG export can preserve standard meshgradient shared-edge syntax across multiple rows.  If no
metadata is supplied, assigning #Patches defaults to a single-row mesh for simple programmatic use.  Reading this field
returns zero when no mesh has been defined.

-END-
*********************************************************************************************************************/

static ERR GRADIENTMESH_GET_Rows(extGradientMesh *Self, int &Value)
{
   Value = (Self->Mesh) ? Self->Mesh->rows : 0;
   return ERR::Okay;
}

static ERR GRADIENTMESH_SET_Rows(extGradientMesh *Self, int Value)
{
   return set_mesh_dimension(Self, Value, &MeshGradient::rows, &MeshGradient::cols);
}

/*********************************************************************************************************************

-FIELD-
Mode: Chooses the interpolation mode for the mesh gradient.

By default, corner colours are interpolated bilinearly across each patch, which can leave a visible star or cross
artefact where patch corners meet.  Opting for the `BICUBIC` mode switches to bicubic colour interpolation: colour
derivatives are estimated at each grid corner from the neighbouring patch colours, giving smooth colour transitions
across patch seams.  This matches the `type="bicubic"` mesh gradient mode of the SVG proposal (Inkscape's "smooth
colors" option).  Patch geometry is unaffected; only the colour surface changes.

The setting is a rendering mode and is retained when #Patches is reassigned.

-END-
*********************************************************************************************************************/

static ERR GRADIENTMESH_SET_Mode(extGradientMesh *Self, GMT Value)
{
   if (Self->Mode != Value) {
      Self->Mode = Value;
      invalidate_mesh(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
XMLDef: Returns the `meshgradient` element name without attributes.

The string omits angle brackets, common gradient attributes and child elements.

-END-
*********************************************************************************************************************/

static ERR GRADIENTMESH_GET_XMLDef(extGradientMesh *, std::string &Value)
{
   Value = "meshgradient";
   return ERR::Okay;
}

//********************************************************************************************************************

#include "gradient_mesh_def.cpp"

static const FieldArray clGradientMeshFields[] = {
   glUnsupportedColour,
   glUnsupportedColourMap,
   glUnsupportedSpreadMethod,
   glUnsupportedStops,
   // Mesh fields
   { "Mode",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMESH_SET_Mode, &clGradientMeshGMT },
   { "Rows",         FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, GRADIENTMESH_GET_Rows, GRADIENTMESH_SET_Rows },
   { "Columns",      FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, GRADIENTMESH_GET_Columns, GRADIENTMESH_SET_Columns },
   { "Patches",      FDF_VIRTUAL|FDF_VECTOR|FDF_STRUCT|FDF_RW|FDF_PURE|FDF_CONST_SPAN,
      GRADIENTMESH_GET_Patches, GRADIENTMESH_SET_Patches, "MeshPatchRecord" },
   { "XMLDef",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTMESH_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_mesh(void)
{
   return register_gradient_class<extGradientMesh>(clGradientMesh, clGradientMeshActions,
      clGradientMeshFields);
}
