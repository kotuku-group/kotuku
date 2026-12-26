// Relevant SVG materials:
// https://www.w3.org/TR/SVG11/animate.html#ToAttribute
// https://www.w3.org/TR/2001/REC-smil-animation-20010904

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include "anim_timeline.h"
#include "anim_generated.h"

static const double DEG2RAD = 0.01745329251994329576923690768489;  // Multiple any angle by this value to convert to radians
static const double RAD2DEG = 57.295779513082320876798154814105;
static const int MAX_VALUES = 8;

//********************************************************************************************************************

enum class AT : char { // Transform Type
   NIL = 0, TRANSLATE = 1, SCALE, ROTATE, SKEW_X, SKEW_Y
};

enum class ADD : char { // Additive
   SUM = 0, REPLACE
};

enum class ATT : char { // Attribute Type
   AUTO = 0, CSS, XML
};

enum class ART: char {
   NIL = 0,
   AUTO,
   AUTO_REVERSE,
   FIXED
};

enum class CMODE : char { // Specifies the interpolation mode for the animation.
   LINEAR = 0, // Simple linear interpolation between values is used to calculate the animation function.
   DISCRETE,   // The animation function will jump from one value to the next without any interpolation.
   PACED,      // Defines interpolation to produce an even pace of change across the animation. This is only supported for values that define a linear numeric range, and for which some notion of "distance" between points can be calculated (e.g. position, width, height, etc.).  Any keyTimes or keySplines will be ignored.
   SPLINE      // Interpolates from one value in the values list to the next according to a time function defined by a cubic Bezier spline. The points of the spline are defined in the keyTimes attribute, and the control points for each interval are defined in the keySplines attribute.
};

//********************************************************************************************************************

template <class T = double> double dist(const kt::POINT<T> &A, const kt::POINT<T> &B)
{
   if (A == B) return 0;
   double a = std::abs(B.x - A.x);
   double b = std::abs(B.y - A.y);
   if (a > b) std::swap(a, b);
   return b + 0.428 * a * a / b; // Error level of ~1.04%
   //return std::sqrt((a * a) + (b * b)); // Full accuracy
}

//********************************************************************************************************************

class anim_base : public anim_timeline {
public:
   struct spline_point {
      kt::POINT<float> point;
      float angle;
      float cos_angle = 0;
      spline_point(kt::POINT<float> pPoint, float pAngle) : point(pPoint), angle(pAngle) { }
   };

   using DISTANCES = std::vector<double>;
   using SPLINE_POINTS = std::vector<spline_point>;

   class spline_path {
   public:
      SPLINE_POINTS points;
      spline_path(SPLINE_POINTS pPoints) : points(pPoints) { }
   };

   // Variables

   extSVG *svg;
   std::vector<std::string> values; // Set of discrete values that override 'from', 'to', 'by'
   std::vector<double> timing;      // Key times.  Ignored if duration < 0
   std::vector<double> key_points;  // Key points
   DISTANCES distances;             // Maps directly to 'points' or 'values' for paced calculations
   std::string from;                // Start from this value. Ignored if 'values' is defined.
   std::string to, by;              // Note that 'to' and 'by' are mutually exclusive, with 'to' as the preference.
   std::string target_attrib;       // Name of the target attribute affected by the From and To values.
   std::string target_attrib_orig;  // Original value of the target attribute, retained for restoration
   std::string target_ref;         // Explicit target to look up after the scene is built
   std::vector< std::pair<kt::POINT<double>, kt::POINT<double> > > splines; // Key splines
   std::vector<spline_path> spline_paths;
   double total_dist = 0;      // Total distance between all value nodes
   OBJECTID target_vector = 0;
   CMODE  calc_mode    = CMODE::LINEAR;
   ATT    attrib_type  = ATT::AUTO;
   ADD    additive     = ADD::REPLACE;
   bool   accumulate   = false;
   bool   non_interpolating = false; // True for <set>, which applies target values directly.

   // Functionality

   anim_base(extSVG *pSVG, OBJECTID pTarget) : svg(pSVG), target_vector(pTarget) { }

   double get_dimension(objVector &, FIELD);
   template <class PARSE> double sample_scalar(PARSE &&, bool = true);
   double interpolate_numeric(double, double, double, double, double = 0) const;
   static double interval_seek(double, double, double) noexcept;
   static double mod_seek(double, int) noexcept;
   static double spline_seek(const spline_path &, double) noexcept;
   size_t value_interval(size_t Count, double &Progress) const noexcept;
   size_t discrete_index(size_t Count) const noexcept;
   double range_progress() const noexcept;
   template <class DISTANCE> void select_values(DISTANCE &&, size_t &From, size_t &To, double &Progress,
      bool CacheDistances = false);
   std::string get_string();
   FRGB get_colour_value(Object &);

   virtual bool is_valid() {
      if (values.size() >= 2) return true;
      if ((!to.empty()) or (!by.empty())) return true;
      return false;
   }

   // The number of intervals that keySplines must describe, or zero if they are not used.
   virtual size_t spline_intervals() const {
      return values.empty() ? 1 : values.size() - 1;
   }

   // calcMode 'spline' requires exactly one keySpline for each interval.
   bool has_valid_splines() const {
      if (calc_mode != CMODE::SPLINE) return true;
      const auto intervals = spline_intervals();
      return (not intervals) or (spline_paths.size() IS intervals);
   }
};

//********************************************************************************************************************

class anim_transform : public anim_base {
public:
   VectorMatrix matrix; // Exclusive transform matrix for animation.
   AT type = AT::NIL;

   anim_transform(extSVG *pSVG, OBJECTID pTarget) : anim_base(pSVG, pTarget) { }

   void perform();

   std::string type_name() {
      switch (type) {
         case AT::TRANSLATE: return "translate";
         case AT::SCALE:     return "scale";
         case AT::ROTATE:    return "rotate";
         case AT::SKEW_X:    return "skewX";
         case AT::SKEW_Y:    return "skewY";
         default: return "?";
      }
   }
};

//********************************************************************************************************************

class anim_motion : public anim_base {
public:
   ART auto_rotate = ART::NIL; // Inline rotation along the path
   double rotate = 0; // Fixed angle rotation
   std::string mpath_ref; // Resolved after the drawable tree has been built
   objVector *mpath = nullptr; // External vector path (untracked)
   kt::GuardedObject<objVector> path; // Client provided path sequence
   std::vector<kt::POINT<float>> points;
   std::vector<size_t> subpath_starts;
   std::vector<float> angles; // Precalc'd angles for rotation along paths
   int path_timestamp = 0;

   anim_motion(extSVG *pSVG, OBJECTID pTarget) : anim_base(pSVG, pTarget) {
      calc_mode = CMODE::PACED;
   }

   size_t spline_intervals() const override {
      if (not key_points.empty()) return key_points.size() - 1;
      if (mpath or path.id) return 1; // A path is a single interval unless divided by keyPoints
      return anim_base::spline_intervals();
   }

   bool to_only() const {
      return (not mpath) and (not path.id) and (values.size() < 2) and from.empty() and (not to.empty());
   }

   void perform(objVector &, VectorMatrix &);
   void precalc_angles(bool SeparateSubpaths);
   double get_total_dist();
   size_t distance_interval(double Fraction, double &Progress);

   bool is_valid() {
      if (values.size() >= 2) return true;
      if (path.id) return true;
      if (mpath) return true;
      if ((!to.empty()) or (!by.empty())) return true;
      return false;
   }
};

//********************************************************************************************************************

// Track only the unit references used by an animation's parsed keyframes.

struct text_position_metrics {
   std::optional<double> extent;
   std::optional<double> font_size;
};

class anim_value : public anim_base {
   using PATH = kt::vector<PathCommand>;

   // Path ('d') animation state.  Keyframes are parsed once to canonical form by vec::ParsePath(); the remaining
   // buffers are reused on every frame.

   std::vector<PATH> path_values; // Keyframes from 'values', or 'from' and 'to' (or 'from' + 'by'), or 'to' / 'by'
   PATH path_scratch;             // The path computed for the current frame
   PATH path_original;            // The underlying path, for to-only, by-only and additive animations
   PATH path_endpoint;            // The underlying path + 'by', for by-only animations
   bool path_prepared = false;
   bool path_valid = false;

   using number_list = std::vector<double>;
   std::vector<number_list> list_frames;
   std::vector<double> list_distances;
   bool list_prepared = false;
   text_position_metrics list_metrics;

   bool prepare_path();
   bool select_path_frames(const PATH *&, const PATH *&, double &);

public:
   double root_font_size = 16;
   bool prepare_list(uint32_t, objVectorText * = nullptr);
   bool sample_list(uint32_t, number_list &, objVectorText * = nullptr);
   XTag *tag = nullptr; // The target element's tag
   int source_tag_id;   // The animation element's position in the source XML
   AnimTarget location;
   std::string_view transform_function; // For animateTransform on definition objects

   anim_value(extSVG *pSVG, OBJECTID pTarget, XTag *pTag, int SourceTagID = 0) :
      anim_base(pSVG, pTarget), tag(pTag), source_tag_id(SourceTagID) { }
   bool set_value(Object &, const AnimAttrDesc &, const AnimTarget &);
   void apply_path(objVectorPath &Path);
   void set_orig_value(svgState &);
   std::string read_orig_value(Object &, const std::string &);
   std::string read_base_value(Object &, const AnimAttrDesc &, const AnimTarget &, const std::string &);

   bool is_valid() override {
      // A single path keyframe is valid and applies for the whole duration.
      if ((target_attrib IS "d") and (not values.empty())) return true;
      return anim_base::is_valid();
   }
};

//********************************************************************************************************************
// The value source for apply_generated_attr(): an animation to sample at its current time, or a fixed value when an
// effect is removed and the base value is restored.

struct AnimSample {
   anim_value *anim = nullptr;
   std::string_view value;
   [[nodiscard]] bool restoring() const noexcept { return not anim; }
};

static const AnimAttrDesc * anim_attribute(const AnimElementDesc &, std::string_view Name) noexcept;

template <class T = float> double get_angle(kt::POINT<T> &A, kt::POINT<T> &B) {
   return std::atan2(B.y - A.y, B.x - A.x) * RAD2DEG;
}
