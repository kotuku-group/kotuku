module namespace v = "urn:visibility";

declare %private variable $v:offset := 5;
declare %private function v:increment($n) { $n + $v:offset };
declare %public variable $v:peer := v:increment(10);
