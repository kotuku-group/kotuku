module namespace lib = "urn:catch";

declare %private function lib:value() { 1 };
declare function lib:answer() { try { lib:value() } catch * { count() } };
