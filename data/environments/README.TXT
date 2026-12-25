These images are used as a standard rendering reference throughout the system.  Deleting them will lead to unusual system errors and graphics defects.

All SVG panoramas except the Checker.svg calibration chart emit HDR light by default. Keep the default when
a filter needs highlights above white for reflections, bloom or tone mapping.

For an SDR-only pattern, request the 8-bit panorama directly. This reduces the source pixels retained by ImageFX
from 8 MiB to 2 MiB at 1024 x 512 and preserves the original SDR appearance.

  <feImage href="environments:Entrance.svg?hdr=0" preserveAspectRatio="none" result="panorama"/>

Use &amp; between parameters in XML, for example environments:Church.svg?hdr=0&amp;brightness=1.5.
When passing the path through another document's query string, encode the inner query. For example,
sofa.svg?environment=environments%3AEntrance.svg%3Fhdr%3D0 selects Entrance in SDR.
