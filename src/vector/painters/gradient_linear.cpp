/*********************************************************************************************************************

-CLASS-
GradientLinear: Linear colour gradient paint server.

GradientLinear draws a colour ramp along the line defined by `(X1, Y1)` and `(X2, Y2)`.  The object must be registered
with a @VectorScene via @VectorScene.AddDef() before it can be referenced by vector fill or stroke attributes.

-END-

*********************************************************************************************************************/

/*********************************************************************************************************************
-FIELD-
X1: Initial X coordinate for the gradient.

The `(X1, Y1)` field values define the starting coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

*********************************************************************************************************************/

static ERR GRADIENTLINEAR_SET_X1(extGradientLinear *Self, Unit &Value)
{
   return set_gradient_unit(Self, Self->X1, Value);
}

/*********************************************************************************************************************
-FIELD-
X2: Final X coordinate for the gradient.

The `(X2, Y2)` field values define the end coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

*********************************************************************************************************************/

static ERR GRADIENTLINEAR_SET_X2(extGradientLinear *Self, Unit &Value)
{
   return set_gradient_unit(Self, Self->X2, Value);
}

/*********************************************************************************************************************
-FIELD-
Y1: Initial Y coordinate for the gradient.

The `(X1, Y1)` field values define the starting coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

*********************************************************************************************************************/

static ERR GRADIENTLINEAR_SET_Y1(extGradientLinear *Self, Unit &Value)
{
   return set_gradient_unit(Self, Self->Y1, Value);
}

/*********************************************************************************************************************
-FIELD-
Y2: Final Y coordinate for the gradient.

The `(X2, Y2)` field values define the end coordinate for mapping linear gradients.  Coordinate values can be
expressed as units that are scaled to the target space.

-END-
*********************************************************************************************************************/

static ERR GRADIENTLINEAR_SET_Y2(extGradientLinear *Self, Unit &Value)
{
   return set_gradient_unit(Self, Self->Y2, Value);
}

/*********************************************************************************************************************
-FIELD-
XMLDef: Returns an SVG compliant XML string that describes the effect.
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
   { "X1", FDF_UNIT|FDF_RW, nullptr, GRADIENTLINEAR_SET_X1 },
   { "Y1", FDF_UNIT|FDF_RW, nullptr, GRADIENTLINEAR_SET_Y1 },
   { "X2", FDF_UNIT|FDF_RW, nullptr, GRADIENTLINEAR_SET_X2 },
   { "Y2", FDF_UNIT|FDF_RW, nullptr, GRADIENTLINEAR_SET_Y2 },
   { "XMLDef", FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTLINEAR_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_linear(void)
{
   clGradientLinear = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::GRADIENT),
      fl::ClassID(CLASSID::GRADIENTLINEAR),
      fl::Name("GradientLinear"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradientLinearActions),
      fl::Fields(clGradientLinearFields),
      fl::Size(sizeof(extGradientLinear)),
      fl::Path(MOD_PATH));

   return clGradientLinear ? ERR::Okay : ERR::AddClass;
}
