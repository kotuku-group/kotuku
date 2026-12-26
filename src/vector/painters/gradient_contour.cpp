/*********************************************************************************************************************

-CLASS-
GradientContour: Contour-following colour gradient paint server.

GradientContour follows the contours of the target vector path.  `Floor` controls the colour ramp floor and
`Multiplier` controls the ramp scale.

This gradient operates exclusively in `BOUNDING_BOX` space.  If @Gradient.Units is set to `USERSPACE` it will be
reset to `BOUNDING_BOX` during initialisation.

-END-

*********************************************************************************************************************/

extGradientContour::extGradientContour(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept :
   extGradient(ClassPtr, ObjectID) { }

extGradientContour::~extGradientContour() = default;

//********************************************************************************************************************

static ERR GRADIENTCONTOUR_Init(extGradientContour *Self)
{
   kt::Log log;

   if (Self->Units IS VUNIT::USERSPACE) {
      log.warning("Contour gradients are not compatible with Units.USERSPACE.");
      Self->Units = VUNIT::BOUNDING_BOX;
   }

   if (Self->Floor >= Self->Multiplier) return log.warning(ERR::OutOfRange);

   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Floor: Colour ramp floor for contour gradients.
Range: [0,)

The Floor value is used as the floor for contour gradient colour values.  It has a valid range of `0 &lt;= Floor &lt;
Multiplier`; the constraint against #Multiplier is enforced at initialisation.

*********************************************************************************************************************/

static ERR GRADIENTCONTOUR_SET_Floor(extGradientContour *Self, double Value)
{
   if (Value < 0) return ERR::OutOfRange;
   Self->Floor = Value;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Multiplier: Colour ramp multiplier for contour gradients.
Range: [0.01,10]

The Multiplier value acts as a multiplier for contour gradient colour values.  At initialisation, #Floor must be less
than Multiplier.

-END-
*********************************************************************************************************************/

static ERR GRADIENTCONTOUR_SET_Multiplier(extGradientContour *Self, double Value)
{
   if ((Value < 0.01) or (Value > 10)) return ERR::OutOfRange;
   Self->Multiplier = Value;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
XMLDef: Returns an SVG compliant XML string that describes the effect.
-END-
*********************************************************************************************************************/

static ERR GRADIENTCONTOUR_GET_XMLDef(extGradientContour *Self, std::string &Value)
{
   std::stringstream stream;
   stream << "contourGradient";
   gradient_xml_attr(stream, "floor", Self->Floor);
   gradient_xml_attr(stream, "multiplier", Self->Multiplier);
   Value = stream.str();
   return ERR::Okay;
}

//********************************************************************************************************************

#include "gradient_contour_def.cpp"

static const FieldArray clGradientContourFields[] = {
   { "Floor",      FDF_DOUBLE|FDF_RW, nullptr, GRADIENTCONTOUR_SET_Floor },
   { "Multiplier", FDF_DOUBLE|FDF_RW, nullptr, GRADIENTCONTOUR_SET_Multiplier },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTCONTOUR_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_contour(void)
{
   clGradientContour = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::GRADIENT),
      fl::ClassID(CLASSID::GRADIENTCONTOUR),
      fl::Name("GradientContour"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradientContourActions),
      fl::Fields(clGradientContourFields),
      fl::Size(sizeof(extGradientContour)),
      fl::Path(MOD_PATH));

   return clGradientContour ? ERR::Okay : ERR::AddClass;
}
