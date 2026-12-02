-keepattributes Signature,InnerClasses,EnclosingMethod,*Annotation*

# Qt Android runtime and JNI bindings
-keep class org.qtproject.** { *; }
-dontwarn org.qtproject.**

# Zinc Android classes and JNI callbacks (including InAppUpdateBridge native methods)
-keep class com.zincnotes.** { *; }
-keepclasseswithmembernames class com.zincnotes.** {
    native <methods>;
}

# Google Play In-App Updates SDK
-keep class com.google.android.play.core.** { *; }
-dontwarn com.google.android.play.core.**
