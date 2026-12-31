/*********************************************************************************************************************

-CLASS-
GradientLinear: Linear colour gradient paint server.

GradientLinear draws a colour ramp along the line defined by `(X1, Y1)` and `(X2, Y2)`.  The object must be registered
with a @VectorScene via @VectorScene.AddDef() before it can be referenced by vector fill or stroke attributes.

-END-

-FIELD-
X1: Initial X coordinate for the gradient.

The `(X1, Y1)` field values define the starting coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

-FIELD-
X2: Final X coordinate for the gradient.

The `(X2, Y2)` field values define the end coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

-FIELD-
Y1: Initial Y coordinate for the gradient.

The `(X1, Y1)` field values define the starting coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

-FIELD-
Y2: Final Y coordinate for the gradient.

The `(X2, Y2)` field values define the end coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

-FIELD-
XMLDef: Returns the `linearGradient` element name with its start and end coordinates.

The string omits angle brackets, common gradient attributes and child elements.

-END-
*********************************************************************************************************************/

static ERR GRADIENTLINEAR_GET_XMLDef(extGradientLinear *Self, std::string &Value)
{
   std::stringstream stream;
   stream << "linearGradient";
   gradient_xml_attr(stream, "x1", Self->X1);
   gradient_xml_attr(stream, "y1", Self->Y1);
   gradient_xml_attr(stream, "x2", Self->X2);
   gradient_xml_attr(stream, "y2", Self->Y2);
   Value = stream.str();
   return ERR::Okay;
}

//********************************************************************************************************************

#include "gradient_linear_def.cpp"

static const FieldArray clGradientLinearFields[] = {
   { "X1",     FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientLinear, &extGradientLinear::X1> },
   { "Y1",     FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientLinear, &extGradientLinear::Y1> },
   { "X2",     FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientLinear, &extGradientLinear::X2> },
   { "Y2",     FDF_UNIT|FDF_RW, nullptr, set_unit_field<extGradientLinear, &extGradientLinear::Y2> },
   { "XMLDef", FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTLINEAR_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_linear(void)
{
   return register_gradient_class<extGradientLinear>(clGradientLinear, clGradientLinearActions,
      clGradientLinearFields);
}
