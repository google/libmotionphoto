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

package com.google.libmotionphoto.motionphoto;

/** JNI interface for the motion photo C++ library. */
class MotionPhotoJni {
  private MotionPhotoJni() {}

  static {
    System.loadLibrary("motion_photo_jni");
  }

  /** Callback interface for receiving output messages from the native library. */
  public interface OutputCallback {
    void onOutput(String message);
  }

  static native int builder(MotionPhotoBuilder.Params params, OutputCallback callback);

  static native int builderFromMemory(
      byte[] imageBytes,
      byte[] videoBytes,
      String momentsXmp,
      long presentationTimestampUs,
      String outputImageFile,
      OutputCallback callback);

  static native int checker(String motionPhotoFile, OutputCallback callback);

  static native int extractor(MotionPhotoExtractor.Params params, OutputCallback callback);

  /** A native entry point that is absent from the Lite library. */
  interface FullOnlyCall {
    int run();
  }

  /**
   * Runs a builder/extractor entry point, translating the missing-symbol error raised by the Lite
   * libmotion_photo_jni.so (detection + extraction only) into a clear exception. Being a method of
   * this class, the library is loaded before the call, so load failures still propagate as is.
   */
  static int callFullOnly(String api, FullOnlyCall call) {
    try {
      return call.run();
    } catch (UnsatisfiedLinkError e) {
      throw new UnsupportedOperationException(
          api + " is not available in the Lite libmotion_photo_jni build; use the full library.", e);
    }
  }
}
