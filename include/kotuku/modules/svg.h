#pragma once

// Name:      svg.h
// Copyright: Paul Manias © 2010-2026
// Generator: idl-c

#include <kotuku/main.h>

#define MODVERSION_SVG (1)

#ifdef __cplusplus
#include <string_view>
#endif

class objSVG;

// SVG flags.

enum class SVF : uint32_t {
   NIL = 0,
   AUTOSCALE = 0x00000001,
   ALPHA = 0x00000002,
   ENFORCE_TRACKING = 0x00000004,
   ALLOW_EXTERNAL_DATA = 0x00000008,
   STATIC = 0x00000010,
   HDR = 0x00000020,
};

DEFINE_ENUM_FLAG_OPERATORS(SVF)

// Images available from an SVG document.

enum class SVGM : uint32_t {
   NIL = 0,
   DIFFUSE = 0x00000001,
   BUMP = 0x00000002,
   NORMAL = 0x00000004,
   AO = 0x00000008,
   ROUGHNESS = 0x00000010,
   METALLIC = 0x00000020,
   REFLECTIVITY = 0x00000040,
   FINAL = 0x00000080,
};

DEFINE_ENUM_FLAG_OPERATORS(SVGM)

// SVG class definition

#define VER_SVG (1.000000)

// SVG methods

namespace svg {
struct Render { objBitmap *Bitmap; int X; int Y; int Width; int Height; static const AC id = AC(-1); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct ParseSymbol { std::string_view ID; objVectorViewport *Viewport; static const AC id = AC(-2); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct CheckParamResource { std::string_view Name; std::string_view Value; static const AC id = AC(-3); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objSVG : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SVG;
   static constexpr CSTRING CLASS_NAME = "SVG";

   using create = kt::Create<objSVG>;
   objSVG(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   OBJECTPTR Target;                // Destination container for the generated SVG scene graph elements.
   std::string Path;                // File system path to the source SVG document.
   std::string Title;               // The title of the SVG document.
   std::string Statement;           // String containing complete SVG document markup.
   std::string Colour;              // Defines the default fill to use for currentColor references.
   objVectorViewport * Viewport;    // Reference to the primary VectorViewport containing the SVG document content.
   objVectorScene * Scene;          // Reference to the VectorScene object containing the SVG scene graph.
   int       Frame;                 // Constrains rendering to a specific frame number for frame-based display systems.
   SVF       Flags;                 // SVG processing options and document status.
   int       FrameRate;             // Controls the maximum frame rate for SVG animation playback.

   // Action stubs

   inline ERR activate() noexcept { return Action(AC::Activate, this, nullptr); }
   inline ERR dataFeed(OBJECTPTR Object, DATA Datatype, std::span<const int8_t> Buffer) noexcept {
      struct acDataFeed args = { Object, Datatype, Buffer };
      return Action(AC::DataFeed, this, &args);
   }
   inline ERR deactivate() noexcept { return Action(AC::Deactivate, this, nullptr); }
   inline ERR getKey(std::string_view Key, std::string &Value) noexcept {
      struct acGetKey args = { Key, &Value };
      auto error = Action(AC::GetKey, this, &args);
      if (error != ERR::Okay) Value.clear();
      return error;
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR saveImage(OBJECTPTR Dest, CLASSID ClassID = CLASSID::NIL) noexcept {
      struct acSaveImage args = { Dest, { ClassID } };
      return Action(AC::SaveImage, this, &args);
   }
   inline ERR saveToObject(OBJECTPTR Dest, CLASSID ClassID = CLASSID::NIL) noexcept {
      struct acSaveToObject args = { Dest, { ClassID } };
      return Action(AC::SaveToObject, this, &args);
   }
   inline ERR seek(double Offset, SEEK Position = SEEK::CURRENT) noexcept {
      struct acSeek args = { Offset, Position };
      return Action(AC::Seek, this, &args);
   }
   inline ERR seekStart(double Offset) noexcept { return seek(Offset, SEEK::START); }
   inline ERR seekEnd(double Offset) noexcept { return seek(Offset, SEEK::END); }
   inline ERR seekCurrent(double Offset) noexcept { return seek(Offset, SEEK::CURRENT); }
   inline ERR acSetKey(std::string_view FieldName, std::string_view Value) noexcept {
      struct acSetKey args = { FieldName, Value };
      return Action(AC::SetKey, this, &args);
   }
   inline ERR render(objBitmap * Bitmap, int X, int Y, int Width, int Height) noexcept {
      struct svg::Render args = { Bitmap, X, Y, Width, Height };
      return Action(AC(-1), this, &args);
   }
   inline ERR parseSymbol(const std::string_view &ID, objVectorViewport * Viewport) noexcept {
      struct svg::ParseSymbol args = { ID, Viewport };
      return Action(AC(-2), this, &args);
   }
   inline ERR checkParamResource(const std::string_view &Name, const std::string_view &Value) noexcept {
      struct svg::CheckParamResource args = { Name, Value };
      return Action(AC(-3), this, &args);
   }

   // Customised field getting

   inline ERR getTarget(OBJECTPTR &Value) noexcept {
      Value = this->Target;
      return ERR::Okay;
   }

   inline ERR getPath(std::string_view &Value) noexcept {
      Value = this->Path;
      return ERR::Okay;
   }

   inline ERR getTitle(std::string_view &Value) noexcept {
      Value = this->Title;
      return ERR::Okay;
   }

   inline ERR getStatement(std::string_view &Value) noexcept {
      Value = this->Statement;
      return ERR::Okay;
   }

   inline ERR getColour(std::string_view &Value) noexcept {
      Value = this->Colour;
      return ERR::Okay;
   }

   inline ERR getViewport(objVectorViewport * &Value) noexcept {
      Value = this->Viewport;
      return ERR::Okay;
   }

   inline ERR getScene(objVectorScene * &Value) noexcept {
      Value = this->Scene;
      return ERR::Okay;
   }

   inline ERR getFrame(int &Value) noexcept {
      Value = this->Frame;
      return ERR::Okay;
   }

   inline ERR getFlags(SVF &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getFrameRate(int &Value) noexcept {
      Value = this->FrameRate;
      return ERR::Okay;
   }

   inline ERR getAvailableMaps(SVGM &Value) noexcept {
      auto field = &this->Class->Dictionary[0];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getBumpDepth(double &Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getOutputMode(SVGM &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getParamSchema(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getErrors(std::span<std::string> &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getFrameCallback(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->GetValue(this, &Value);
   }

   inline ERR getParamNames(std::span<std::string> &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getPosition(double &Value) noexcept {
      auto field = &this->Class->Dictionary[13];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDuration(double &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setTarget(OBJECTPTR Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x08000501, Value);
   }

   inline ERR setPath(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setTitle(const std::string_view &Value) noexcept {
      this->Title = Value;
      return ERR::Okay;
   }

   inline ERR setStatement(const std::string_view &Value) noexcept {
      this->Statement = Value;
      return ERR::Okay;
   }

   inline ERR setColour(const std::string_view &Value) noexcept {
      this->Colour = Value;
      return ERR::Okay;
   }

   inline ERR setFrame(const int Value) noexcept {
      this->Frame = Value;
      return ERR::Okay;
   }

   inline ERR setFlags(const SVF Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFrameRate(const int Value) noexcept {
      auto field = &this->Class->Dictionary[1];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const SVGM Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFrameCallback(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

};