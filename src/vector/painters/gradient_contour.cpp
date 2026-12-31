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

static void invalidate_contour(extGradientContour *Self)
{
   if (Self->initialised()) Self->modified();
}

static ERR GRADIENTCONTOUR_Init(extGradientContour *Self)
{
   return init_distance_gradient(Self);
}

/*********************************************************************************************************************
-FIELD-
Floor: Colour ramp floor for contour gradients.
Range: [0,)

The Floor value is used as the floor for contour gradient colour values.  It has a valid range of `0 &lt;= Floor &lt;
Multiplier`; the constraint against #Multiplier is enforced at initialisation.

-FIELD-
Multiplier: Colour ramp multiplier for contour gradients.
Range: [0.01,10]

The Multiplier value acts as a multiplier for contour gradient colour values.  At initialisation, #Floor must be less
than Multiplier.

-FIELD-
XMLDef: Returns the `contourGradient` element name with its floor and multiplier.

The string omits angle brackets, common gradient attributes and child elements.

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
   { "Floor",      FDF_DOUBLE|FDF_RW, nullptr, set_gradient_floor<extGradientContour, invalidate_contour> },
   { "Multiplier", FDF_DOUBLE|FDF_RW, nullptr, set_gradient_multiplier<extGradientContour, invalidate_contour> },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTCONTOUR_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_contour(void)
{
   return register_gradient_class<extGradientContour>(clGradientContour, clGradientContourActions,
      clGradientContourFields);
}
