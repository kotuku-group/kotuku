/*********************************************************************************************************************

-CLASS-
GradientDiamond: Diamond colour gradient paint server.

GradientDiamond draws a square-shaped colour ramp from a centre point.

-FIELD-
CX: The horizontal centre point of the gradient.

The `(CX, CY)` coordinates define the centre point from which the diamond gradient expands.  By default,
the centre point is set to `50%`.

-FIELD-
CY: The vertical centre point of the gradient.

The `(CX, CY)` coordinates define the centre point from which the diamond gradient expands.  By default,
the centre point is set to `50%`.

-FIELD-
Radius: The radius of the gradient.
Range: [0,)

The radius of the diamond gradient can be defined as a fixed unit or scaled relative to its container.  A default
radius of 50% applies if this field is not set.

-FIELD-
XMLDef: Returns the `diamondGradient` element name with its centre and radius.

The string omits angle brackets, common gradient attributes and child elements.

-END-
*********************************************************************************************************************/

static ERR GRADIENTDIAMOND_GET_XMLDef(extGradientDiamond *Self, std::string &Value)
{
   std::stringstream stream;
   stream << "diamondGradient";
   gradient_xml_attr(stream, "cx", Self->CX);
   gradient_xml_attr(stream, "cy", Self->CY);
   gradient_xml_attr(stream, "r", Self->Radius);
   Value = stream.str();
   return ERR::Okay;
}

//********************************************************************************************************************

#include "gradient_diamond_def.cpp"

static const FieldArray clGradientDiamondFields[] = {
   { "CX",      FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientDiamond, &extGradientDiamond::CX> },
   { "CY",      FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientDiamond, &extGradientDiamond::CY> },
   { "Radius",  FDF_UNIT|FDF_RW, nullptr,
      set_non_negative_unit_field<extGradientDiamond, &extGradientDiamond::Radius> },
   { "XMLDef",  FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTDIAMOND_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_diamond(void)
{
   return register_gradient_class<extGradientDiamond>(clGradientDiamond, clGradientDiamondActions,
      clGradientDiamondFields);
}
