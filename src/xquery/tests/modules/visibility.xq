xquery version "3.0";
module namespace v = "urn:visibility";

declare %private variable $v:offset := 2;
declare %private function v:increment($n) { $n + $v:offset };
declare %public function v:answer() { v:increment(40) };
