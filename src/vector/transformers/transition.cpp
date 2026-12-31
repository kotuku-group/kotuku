/*********************************************************************************************************************

-CLASS-
VectorTransition: Transitions are used to incrementally apply transforms over distance.

The VectorTransition class is used to gradually transform vector shapes over the length of a path.  This feature is
not SVG compliant, though it can be utilised from SVG files via the 'xvg:' name space.

The transition is defined as a series of stops and transform instructions, of which at least 2 are required in order to
interpolate the transforms over distance.  The transform strings are defined as per the SVG guidelines for the
transform attribute.

The following example illustrates the use of a transition in SVG:

<pre>
  &lt;defs&gt;
    &lt;xvg:transition id="hill"&gt;
      &lt;stop offset="0" transform="scale(0.3)"/&gt;
      &lt;stop offset="50%" transform="scale(1.5)"/&gt;
      &lt;stop offset="100%" transform="scale(0.3)"/&gt;
    &lt;/xvg:transition&gt;
  &lt;/defs&gt;

  &lt;rect fill="#ffffff" width="100%" height="100%"/&gt;
  &lt;text x="3" y="80" font-size="19.6" fill="navy" transition="url(#hill)"&gt;This text is morphed by a transition&lt;/text&gt;
</pre>

Transitions are most effective when used in conjunction with the @Vector.GuidePath feature.

-END-

*********************************************************************************************************************/

#include <cmath>
#include <format>
#include <sstream>

//********************************************************************************************************************
// At a repeated interior offset the last matching stop starts the next interval.

static agg::trans_affine interpolate_transition(const extVectorTransition &Transition, double Index)
{
   const auto &stops = Transition.Stops;
   if (Index <= stops.front().Offset) return *stops.front().AGGTransform;
   if (Index >= stops.back().Offset) return *stops.back().AGGTransform;

   const auto right = std::ranges::upper_bound(stops, Index, {}, &TransitionStop::Offset);
   if ((right IS stops.begin()) or (right IS stops.end())) return {};

   const auto &left = *(right - 1);
   const double scale = (Index - left.Offset) / (right->Offset - left.Offset);
   const auto &a = *left.AGGTransform;
   const auto &b = *right->AGGTransform;
   auto mix = [scale](double A, double B) { return A + (B - A) * scale; };

   return { mix(a.sx, b.sx), mix(a.shy, b.shy), mix(a.shx, b.shx),
      mix(a.sy, b.sy), mix(a.tx, b.tx), mix(a.ty, b.ty) };
}

//********************************************************************************************************************

void apply_transition(extVectorTransition *Self, double Index, agg::trans_affine &Transform)
{
   Transform.multiply(interpolate_transition(*Self, Index));
}

//********************************************************************************************************************

void apply_transition_xy(extVectorTransition *Self, double Index, double *X, double *Y)
{
   interpolate_transition(*Self, Index).transform(X, Y);
}

//********************************************************************************************************************

static ERR set_stop_transform(TransitionStop *Stop, std::string_view Commands)
{
   kt::Log log;

   // Empty transforms are permitted - it will result in an identity matrix being created.
   log.traceBranch("%.*s", int(Commands.size()), Commands.data());

   vec::ParseTransform(&Stop->Matrix, Commands);

   auto &m = Stop->Matrix;
   if (Stop->AGGTransform) {
      Stop->AGGTransform->load_all(m.ScaleX, m.ShearY, m.ShearX, m.ScaleY, m.TranslateX, m.TranslateY);
      return ERR::Okay;
   }
   else {
      Stop->AGGTransform.reset(new (std::nothrow) agg::trans_affine(
         m.ScaleX, m.ShearY, m.ShearX, m.ScaleY, m.TranslateX, m.TranslateY));
      if (Stop->AGGTransform) return ERR::Okay;
      else return log.warning(ERR::AllocMemory);
   }
}

//********************************************************************************************************************

static ERR TRANSITION_Free(extVectorTransition *Self) {
   Self->~extVectorTransition();
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR TRANSITION_Init(extVectorTransition *Self)
{
   if (Self->Stops.size() < 2) return kt::Log().warning(ERR::FieldNotSet);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR TRANSITION_New(extVectorTransition *Self) {
   new (Self) extVectorTransition(Self->Class, Self->UID);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Returns an SVG compliant XML string that describes the transition.

The returned XML defines the transition's stop list as `&lt;stop/&gt;` elements, excluding the wrapping
`&lt;xvg:transition/&gt;` element and `id` attribute.
-END-

*********************************************************************************************************************/

static ERR TRANSITION_GET_XMLDef(extVectorTransition *Self, std::string &Value)
{
   std::stringstream stream;

   for (auto &stop : Self->Stops) {
      const auto &m = stop.Matrix;

      stream << "<stop offset=\"" << stop.Offset << "\" transform=\"matrix("
         << std::format("{} {} {} {} {} {}", m.ScaleX, m.ShearY, m.ShearX, m.ScaleY, m.TranslateX, m.TranslateY)
         << ")\"/>";
   }

   Value = stream.str();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Stops: Defines the transforms that will be used at specific stop points.

A valid transition object must consist of at least two stop points in order to transition from one transform to another.
This is achieved by setting the Stops field with an array of Transition structures that define each stop point with
a transform string.  The Transition structure consists of the following fields:

<struct lookup="Transition"/>

*********************************************************************************************************************/

static ERR TRANSITION_SET_Stops(extVectorTransition *Self, std::span<const Transition> &Value)
{
   kt::Log log;
   const int elements = int(Value.size());
   if (elements >= 2) {
      std::vector<TransitionStop> stops;
      stops.reserve(elements);

      double last_offset = 0;
      for (auto i=0; i < elements; i++) {
         const double offset = Value[i].Offset;
         if (not std::isfinite(offset) or (offset > 1.0)) return log.warning(ERR::OutOfRange);
         if (offset < last_offset) return log.warning(ERR::InvalidValue);

         TransitionStop stop;
         stop.Offset = offset;
         if (const auto error = set_stop_transform(&stop, Value[i].Transform); error != ERR::Okay) return error;

         stops.emplace_back(std::move(stop));
         last_offset = offset;
      }

      Self->Stops = std::move(stops);
      Self->modified();
      return ERR::Okay;
   }
   else return log.warning(ERR::DataSize);
}

//********************************************************************************************************************

static const ActionArray clTransitionActions[] = {
   { AC::Free, TRANSITION_Free },
   { AC::Init, TRANSITION_Init },
   { AC::New,  TRANSITION_New },
   { AC::NIL, nullptr }
};

static const FieldArray clTransitionFields[] = {
   { "Stops", FDF_VIRTUAL|FDF_VECTOR|FDF_STRUCT|FDF_W, nullptr, TRANSITION_SET_Stops, "Transition" },
   { "XMLDef", FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, TRANSITION_GET_XMLDef },
   END_FIELD
};

ERR init_transition(void) // The transition is a definition type for creating transitions and not drawing.
{
   clVectorTransition = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTORTRANSITION),
      fl::Name("VectorTransition"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clTransitionActions),
      fl::Fields(clTransitionFields),
      fl::Size(sizeof(extVectorTransition)),
      fl::Path(MOD_PATH));

   return clVectorTransition ? ERR::Okay : ERR::AddClass;
}
