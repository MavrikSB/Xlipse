# SPDX-License-Identifier: GPL-3.0-or-later

-keep class dev.idroid.panel.* { *; }
-keep class rikka.** { *; }
-keep class moe.shizuku.** { *; }
-keep class org.lsposed.hiddenapibypass.** { *; }

-dontobfuscate
-keepattributes SourceFile,LineNumberTable

-dontwarn android.**,dalvik.system.**
