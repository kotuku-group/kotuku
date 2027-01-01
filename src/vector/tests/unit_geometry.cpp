// Included by vector.cpp to exercise geometry and generated field accessors.

static void path_sequence_unit_tests(int &Passed, int &Total)
{
   // Leave the object uninitialised so that reading Sequence does not regenerate its base path.

   extVectorPath::create vector;
   if (not vector.ok()) { Total++; return; }

   auto check = [&](unsigned Command, unsigned Count, bool AddLine) {
      auto &path = vector->BasePath;
      path.remove_all();
      path.move_to(1, 2);
      for (unsigned i=0; i < Count; i++) path.vertices().add_vertex(3, 4, Command);
      if (AddLine) path.line_to(5, 6);

      std::string sequence = "unchanged";
      Total++;
      if ((VECTOR_GET_Sequence(*vector, sequence) IS ERR::InvalidData) and (sequence IS "unchanged")) Passed++;
   };

   for (bool add_line : { false, true }) {
      check(agg::path_cmd_curve3, 1, add_line);
      check(agg::path_cmd_curve4, 1, add_line);
      check(agg::path_cmd_curve4, 2, add_line);
   }
}

//********************************************************************************************************************

static void polygon_endpoint_unit_tests(int &Passed, int &Total)
{
   extVectorPolygon::create polygon;
   if (not polygon.ok()) { Total++; return; }

   for (unsigned count : { 0u, 1u }) {
      polygon->Points.resize(count);
      for (auto accessor : { POLY_GET_X1, POLY_GET_Y1, POLY_GET_X2, POLY_GET_Y2,
                             POLY_SET_X1, POLY_SET_Y1, POLY_SET_X2, POLY_SET_Y2 }) {
         Unit value(1);
         Total++;
         if (accessor(*polygon, value) IS ERR::NoData) Passed++;
      }
   }
}

//********************************************************************************************************************
// Check derived offsets and the inherited virtual field indices against the live class dictionary.

static void gradient_field_unit_tests(int &Passed, int &Total)
{
   Total++;
   objGradientLinear::create gradient;
   if (not gradient.ok()) return;
   Unit x1, y2;
   CM mode;
   std::span<double> values;
   kt::vector<double> brightness { 32.0 };
   if ((gradient->setX1(12.5) IS ERR::Okay) and (gradient->setY2(73.0) IS ERR::Okay) and
       (gradient->init() IS ERR::Okay) and (gradient->setAdjustment(CM::BRIGHTNESS, brightness) IS ERR::Okay) and
       (gradient->getX1(x1) IS ERR::Okay) and (x1.Value IS 12.5) and
       (gradient->getY2(y2) IS ERR::Okay) and (y2.Value IS 73.0) and
       (gradient->getColourMode(mode) IS ERR::Okay) and (mode IS CM::BRIGHTNESS) and
       (gradient->getColourValues(values) IS ERR::Okay) and std::ranges::equal(values, brightness)) Passed++;

   // A caller can edit the live stop span and pass it straight back to the setter.
   Total++;
   extGradientLinear::create paint;
   const std::array<GradientStop, 2> stops = {{ { 0, { 0, 0, 0 } }, { 1, { 0, 0, 0 } } }};
   std::span<GradientStop> edit;
   if ((not paint.ok()) or (paint->setStops(stops) != ERR::Okay) or (paint->init() != ERR::Okay) or
       (paint->getStops(edit) != ERR::Okay) or (edit.size() != 2)) return;
   edit[0].RGB.Red = 1;
   if ((paint->setStops(edit) IS ERR::Okay) and paint->colours() and (paint->colours()->table[0].r IS 255)) Passed++;
}
