/*********************************************************************************************************************

-CLASS-
VectorClip: Clips are used to define complex clipping regions for vectors.

The VectorClip defines a clipping path that can be used by other vectors as a mask.  The clipping path is defined by
creating Vector shapes that are initialised to the VectorClip's #Viewport as child objects.

Vector shapes can utilise a VectorClip by referring to it via the Vector's @Vector.Mask field.

VectorClip objects must be owned by a @VectorScene.  It is valid for a VectorClip to be shared amongst multiple vector
objects within the same scene.  If optimum drawing efficiency is required, we recommend that each VectorClip is
referenced by one vector only.  This will reduce the frequency of path recomputation and redrawing of the clipping
path.

The SVG standard makes a distinction between clipping paths and masks.  Consequently, this distinction also exists
in the VectorClip design, and by default VectorClip objects will operate in path clipping mode.  This means that
the clipping path is constructed as a solid filled area, and stroke instructions are completely ignored.  To create
more complex masks, such as one with a filled gradient, use the `VCLF::APPLY_FILLS` option in #Flags.  If stroking
operations are required, define `VCLF::APPLY_STROKES`.

Finally, for the purposes of UI development it may often be beneficial to set #Units to `VUNIT::BOUNDING_BOX` so that
the clipping path is sized to match the target vector.  A viewbox size of `0 0 1 1` is applied by default, but if a
1:1 match to the target vector is preferred, set the #Viewport @VectorViewport.ViewWidth and
@VectorViewport.ViewHeight to match the target vector's dimensions.

-END-

*********************************************************************************************************************/

extVectorClip::~extVectorClip()
{
   if (Viewport) {
      // An action can keep the viewport alive until after the clip has been freed.
      Viewport->Parent = nullptr;
      ((extVectorViewport *)Viewport)->vpClipOwner = nullptr;
      Viewport = nullptr;
   }
   if (ViewportID) {
      FreeResource(ViewportID);
      ViewportID = 0;
   }
}

//********************************************************************************************************************

static ERR VECTORCLIP_Init(extVectorClip *Self)
{
   kt::Log log;

   if ((int(Self->Units) <= 0) or (int(Self->Units) >= int(VUNIT::END))) {
      log.traceWarning("Invalid Units value of %d", Self->Units);
      return ERR::OutOfRange;
   }

   // A viewport hosts the shapes for determining the clipping path.

   if ((Self->Owner) and (Self->Owner->classID() IS CLASSID::VECTORSCENE)) {
      if ((Self->Viewport = (objVectorViewport *)objVectorViewport::create::global(
            fl::Owner(Self->UID),
            fl::Visibility(VIS::HIDDEN),
            fl::AspectRatio(ARF::NONE),
            fl::X(0), fl::Y(0), fl::Width(1), fl::Height(1) // Target dimensions are defined when drawing
         ))) {

         Self->ViewportID = Self->Viewport->UID;
         ((extVectorViewport *)Self->Viewport)->vpClipOwner = Self;

         if (Self->Units IS VUNIT::BOUNDING_BOX) {
            // In BOUNDING_BOX mode the clip paths will be sized within a viewbox of (0 0 1 1) as required by SVG
            Self->Viewport->setViewWidth(1.0);
            Self->Viewport->setViewHeight(1.0);
         }

         return ERR::Okay;
      }
      else return ERR::CreateObject;
   }
   else return ERR::UnsupportedOwner;
}

//********************************************************************************************************************

static ERR VECTORCLIP_NewChild(extVectorClip *Self, struct acNewChild *Args)
{
   if (Self->initialised()) {
      kt::Log().warning("Child objects not supported - assign this %s to Viewport instead.", Args->Object->className());
      return ERR::NoSupport;
   }
   else return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Flags: Optional flags.
Lookup: VCLF

-END-
*********************************************************************************************************************/

static ERR VECTORCLIP_SET_Flags(extVectorClip *Self, VCLF Value)
{
   if (Self->Flags != Value) {
      Self->Flags = Value;
      Self->ContentVersion++;
      Self->modified();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
SID: String identifier for a vector.

The SID field is provided for SVG support.  Use the existing object name and UID for identification in all other
circumstances.

-FIELD-
Units: Defines the coordinate system for shapes in the clipping #Viewport.

With `BOUNDING_BOX`, the clipping region is relative to the vector that references it.  With `USERSPACE` (the
default), relative dimensions such as percentages and offsets from the far edges resolve against the referencing
vector's parent viewport.

When a @VectorViewport references a `USERSPACE` clip, the viewport's explicit transforms apply to the clip and its
origin comes from the parent viewport.  Set `VCLF::VIEWPORT_RELATIVE` in #Flags to position the clip relative to the
referencing viewport.  The SVG module sets this flag on imported clip paths and masks.
-END-
*********************************************************************************************************************/

static ERR VECTORCLIP_SET_Units(extVectorClip *Self, VUNIT Value)
{
   if (Self->Units != Value) {
      Self->Units = Value;
      Self->ContentVersion++;
      Self->modified();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Viewport: This viewport hosts the Vector objects that will contribute to the clip path.

To define the path(s) that will be used to build the clipping mask, add at least one @Vector object to the viewport
declared here.
-END-
*********************************************************************************************************************/

#include "clip_def.cpp"

static const FieldArray clClipFields[] = {
   { "Viewport", FDF_OBJECT|FDF_R, nullptr },
   { "SID",      FDF_CPPSTRING|FDF_RW },
   { "Units",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORCLIP_SET_Units, &clVectorClipUnits },
   { "Flags",    FDF_INTFLAGS|FDF_RW, nullptr, VECTORCLIP_SET_Flags, &clVectorClipFlags },
   END_FIELD
};

static ERR init_clip(void)
{
   clVectorClip = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTORCLIP),
      fl::Name("VectorClip"),
      fl::Actions(clVectorClipActions),
      fl::Fields(clClipFields),
      fl::Category(CCF::GRAPHICS),
      fl::Size(sizeof(extVectorClip)),
      fl::Path(MOD_PATH));

   return clVectorClip ? ERR::Okay : ERR::AddClass;
}
