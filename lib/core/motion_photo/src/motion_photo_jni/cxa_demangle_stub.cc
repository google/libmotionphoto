// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Linked only into the Android Lite libmotion_photo_jni.so (static libc++).
//
// libmotionphoto never calls abi::__cxa_demangle, but libc++abi's default
// terminate handler references it, which pulls the whole Itanium demangler
// (~130 KB) into the shared library. Defining it here keeps libc++abi's
// cxa_demangle.o out of the link. The only observable effect is that the abort
// message for an uncaught exception shows the mangled type name; the JNI entry
// points catch all exceptions, so that path is not reached in normal use.

#include <cstddef>

extern "C" char* __cxa_demangle(const char* /*mangled_name*/,
                                char* /*output_buffer*/, size_t* /*length*/,
                                int* status) {
  if (status != nullptr) *status = -2;  // "mangled_name is not a valid name".
  return nullptr;
}
