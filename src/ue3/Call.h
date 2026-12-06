#pragma once
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "ue3/Core.h"

// Calling UnrealScript functions by name, through ProcessEvent. Game thread only:
// use GameThread::Post to get there from the menu.
namespace UE3 {


// A function by name on the class or any parent class. 0 if there isn't one.
Obj FindFunction(Obj cls, const char* name);

// Fills a function's parameters by name. Each setter returns false if the name is wrong.
class Args {
 public:
  explicit Args(Obj func);
  bool Int(const char* name, int v);
  bool Float(const char* name, float v);
  bool Object(const char* name, Obj v);
  bool Bool(const char* name, bool v);
  bool Str(const char* name, const std::wstring& v);
  bool Name(const char* name, const char* v);
  // Copies size bytes into a parameter, for structs like the game's big-number mana type.
  bool Raw(const char* name, const void* data, int size);
  // Reads a text parameter or the return value ("ReturnValue") after the call.
  std::wstring GetStr(const char* name);
  // Reads any other parameter or the return value. fallback if the name is wrong.
  int GetInt(const char* name, int fallback = 0);
  float GetFloat(const char* name, float fallback = 0);
  Obj GetObj(const char* name);
  bool GetBool(const char* name);
  bool GetRaw(const char* name, void* out, int size);
  void* Data() { return buf_.data(); }

 private:
  // Where the parameter sits in the buffer and how big it is. offset -1 if missing.
  struct Slot { int offset = -1; int size = 0; Obj prop = 0; };
  Slot Find(const char* name, int wantSize);
  Obj func_;
  std::vector<uint8_t> buf_;
  std::deque<std::wstring> strings_;  // FString params point in here. A deque never moves them, so they last until the call is done
};

// Runs obj.funcName(args) through ProcessEvent. fill sets the parameters before the call and
// read gets the results after it. Returns false, and logs why, if it couldn't.
bool Call(Obj obj, const char* funcName, const std::function<void(Args&)>& fill = {}, const std::function<void(Args&)>& read = {});

}  // namespace UE3
