// Included by vector.cpp to exercise incomplete geometry that the public setters cannot produce.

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
