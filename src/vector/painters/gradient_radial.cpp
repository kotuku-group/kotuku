/*********************************************************************************************************************

-CLASS-
GradientRadial: Radial colour gradient paint server.

GradientRadial draws a colour ramp from a centre point to a radius.  Optional focal coordinates and a focal radius
support displaced radial gradients.

-END-

-FIELD-
CX: The horizontal centre point of the gradient.

The `(CX, CY)` coordinates define the centre point of the radial gradient.  By default, the centre point
is set to `50%`.

-FIELD-
CY: The vertical centre point of the gradient.

The `(CX, CY)` coordinates define the centre point of the radial gradient.  By default, the centre point
is set to `50%`.

-FIELD-
ContainFocal: Confines the focal point to the base radius.

When enabled, the focal point is constrained so that it remains within the base radial gradient circle.

*********************************************************************************************************************/

static ERR GRADIENTRADIAL_SET_ContainFocal(extGradientRadial *Self, int Value)
{
   Self->ContainFocal = Value ? 1 : 0;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FocalRadius: The size of the focal radius for radial gradients.
Range: [0,)

If a radial gradient has a defined focal point by setting #FX and #FY, the FocalRadius can adjust the size of
the focal area.  The default of zero ensures that the focal area matches that defined by #Radius.

-FIELD-
FX: The horizontal focal point for radial gradients.

The `(FX, FY)` coordinates define the focal point for radial gradients.  If left undefined, the focal point
will match the centre of the gradient.

-FIELD-
FY: The vertical focal point for radial gradients.

The `(FX, FY)` coordinates define the focal point for radial gradients.  If left undefined, the focal point
will match the centre of the gradient.

-FIELD-
Radius: The radius of the gradient.
Range: [0,)

The radius of the gradient can be defined as a fixed unit or scaled relative to its container.  A default radius of
50% applies if this field is not set.

-FIELD-
XMLDef: Returns the `radialGradient` element name with its centre, focal point, radius and optional focal mode.

The string omits angle brackets, common gradient attributes and child elements.

-END-
*********************************************************************************************************************/

static ERR GRADIENTRADIAL_GET_XMLDef(extGradientRadial *Self, std::string &Value)
{
   std::stringstream stream;
   stream << "radialGradient";
   gradient_xml_attr(stream, "cx", Self->CX);
   gradient_xml_attr(stream, "cy", Self->CY);
   gradient_xml_attr(stream, "fx", Self->FX);
   gradient_xml_attr(stream, "fy", Self->FY);
   gradient_xml_attr(stream, "r", Self->Radius);
   if (!Self->ContainFocal) stream << " focalPoint=\"unbound\"";
   Value = stream.str();
   return ERR::Okay;
}

//********************************************************************************************************************

#include "gradient_radial_def.cpp"

static const FieldArray clGradientRadialFields[] = {
   { "CX",           FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientRadial, &extGradientRadial::CX> },
   { "CY",           FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientRadial, &extGradientRadial::CY> },
   { "FX",           FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientRadial, &extGradientRadial::FX> },
   { "FY",           FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientRadial, &extGradientRadial::FY> },
   { "Radius",       FDF_UNIT|FDF_RW, nullptr,
      set_non_negative_unit_field<extGradientRadial, &extGradientRadial::Radius> },
   { "FocalRadius",  FDF_UNIT|FDF_RW, nullptr,
      set_non_negative_unit_field<extGradientRadial, &extGradientRadial::FocalRadius> },
   { "ContainFocal", FDF_INT|FDF_RW, nullptr, GRADIENTRADIAL_SET_ContainFocal },
   { "XMLDef",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTRADIAL_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_radial(void)
{
   return register_gradient_class<extGradientRadial>(clGradientRadial, clGradientRadialActions,
      clGradientRadialFields);
}
