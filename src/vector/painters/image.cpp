/*********************************************************************************************************************

-CLASS-
VectorImage: Provides support for the filling and stroking of vectors with bitmap images.

The VectorImage class is used by Vector painting algorithms to fill and stroke vectors with bitmap images.  This is
achieved by initialising a VectorImage object with the desired settings and then registering it with
a @VectorScene via the @VectorScene.AddDef() method.

Any vector within the target scene will be able to utilise the image for filling or stroking by referencing its
name through the @Vector.Fill and @Vector.Stroke fields.  For instance 'url(#logo)'.

It is strongly recommended that the VectorImage is owned by the @VectorScene that is handling the
definition.  This will ensure that the VectorImage is de-allocated when the scene is destroyed.

NOTE: For the rendering of vectors as flattened images, use @VectorPattern.
-END-

*********************************************************************************************************************/

static ERR VECTORIMAGE_Init(extVectorImage *Self)
{
   kt::Log log;

   if (not Self->Bitmap) return log.warning(ERR::FieldNotSet);

   if ((Self->Bitmap->BitsPerPixel != 24) and (Self->Bitmap->BitsPerPixel != 32)) {
      return log.warning(ERR::NoSupport);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
AspectRatio: Flags that affect the aspect ratio of the image within its target vector.
Lookup: ARF

Defining an aspect ratio allows finer control over the position and scale of the image within its target
vector.

<types lookup="ARF"/>

*********************************************************************************************************************/

static ERR VECTORIMAGE_SET_AspectRatio(extVectorImage *Self, ARF Value)
{
   Self->AspectRatio = Value;
   Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Bitmap: Reference to a source bitmap for the rendering algorithm.

Supply a 32-bit @Bitmap directly or set #Image before initialisation.  Assigning a bitmap clears the #Image
reference.  Clearing either field clears both references and suspends painting until a new source is assigned.
The initialisation check also accepts an existing 24-bit bitmap, but both setters require 32-bit input.

*********************************************************************************************************************/

static ERR set_image_source(extVectorImage *Self, objBitmap *Bitmap, objImage *Image)
{
   if (Bitmap and (Bitmap->BitsPerPixel < 32)) {
      kt::Log().warning("The source image must be 32 bit, not %d bit.", Bitmap->BitsPerPixel);
      return ERR::InvalidData;
   }

   Self->Bitmap = Bitmap;
   Self->Image = Image;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

static ERR VECTORIMAGE_SET_Bitmap(extVectorImage *Self, objBitmap *Value)
{
   return set_image_source(Self, Value, nullptr);
}

/*********************************************************************************************************************

-FIELD-
Flags: Optional flags.
Lookup: VIF

Set `WRAP_EDGES` if the image is one tile of a seamless texture.  When the image is scaled, samples that fall outside
the bitmap are then taken from the opposite edge, so tiles that are drawn side by side join without the soft seams
that edge filtering would otherwise produce.  The painted area is unchanged and remains limited to the image as
positioned by #AspectRatio.  The flag applies when #SpreadMethod is `PAD` or `CLIP`; the tiling spread methods
already define their own edge sampling.

*********************************************************************************************************************/

static ERR VECTORIMAGE_SET_Flags(extVectorImage *Self, VIF Value)
{
   Self->Flags = Value;
   Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Image: Supplies the source #Bitmap from an @Image object.

Assigning an image sets #Bitmap to its 32-bit bitmap.  Clearing this field clears both references.

*********************************************************************************************************************/

static ERR VECTORIMAGE_SET_Image(extVectorImage *Self, objImage *Value)
{
   if (Value and (not Value->Bitmap)) return ERR::InvalidData;
   return set_image_source(Self, Value ? Value->Bitmap : nullptr, Value);
}

/*********************************************************************************************************************

-FIELD-
SpreadMethod: Defines image tiling behaviour, if desired.

The SpreadMethod defines the way in which the image is tiled within the target area if it is smaller than the
available space.  It is secondary to the application of #AspectRatio.  The default setting is `CLIP`, which prevents
the image from being tiled.

*********************************************************************************************************************/

static ERR VECTORIMAGE_SET_SpreadMethod(extVectorImage *Self, VSPREAD Value)
{
   Self->SpreadMethod = Value;
   Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Units: Declares the coordinate system to use for the #X and #Y values.

This field declares the coordinate system that is used for values in the #X and #Y fields.  The default is `BOUNDING_BOX`.

-FIELD-
X: Apply a horizontal offset to the image, the origin of which is determined by the #Units value.

-FIELD-
Y: Apply a vertical offset to the image, the origin of which is determined by the #Units value.
-END-

*********************************************************************************************************************/

#include "image_def.cpp"

static const FieldArray clImageFields[] = {
   { "X",            FDF_UNIT|FDF_RW, nullptr, set_unit_field<extVectorImage, &extVectorImage::X> },
   { "Y",            FDF_UNIT|FDF_RW, nullptr, set_unit_field<extVectorImage, &extVectorImage::Y> },
   { "Image",        FDF_OBJECT|FDF_RW, nullptr, VECTORIMAGE_SET_Image, CLASSID::IMAGE },
   { "Bitmap",       FDF_OBJECT|FDF_RW, nullptr, VECTORIMAGE_SET_Bitmap, CLASSID::BITMAP },
   { "Units",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, set_painter_units<extVectorImage>, &clVectorImageUnits },
   { "SpreadMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORIMAGE_SET_SpreadMethod, &clVectorImageSpreadMethod },
   { "AspectRatio",  FDF_INTFLAGS|FDF_RW, nullptr, VECTORIMAGE_SET_AspectRatio, &clVectorImageAspectRatio },
   { "Flags",        FDF_INTFLAGS|FDF_RW, nullptr, VECTORIMAGE_SET_Flags, &clVectorImageFlags },
   END_FIELD
};

//********************************************************************************************************************

ERR init_image(void)
{
   clVectorImage = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTORIMAGE),
      fl::Name("VectorImage"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorImageActions),
      fl::Fields(clImageFields),
      fl::Size(sizeof(extVectorImage)),
      fl::Path(MOD_PATH));

   return clVectorImage ? ERR::Okay : ERR::AddClass;
}
