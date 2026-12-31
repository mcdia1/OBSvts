/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DAndroid.hpp"
#include "Live2DRenderer.hpp"
#include "AndroidJniContext.hpp"

namespace live2d {
static constexpr auto capture = "com/obsproject/studio/ObsFaceCapture";
static constexpr auto analyzer = "com/obsproject/studio/ObsFaceAnalyzer";
static constexpr auto projection = "com/obsproject/studio/ObsProjectionHost";

QString filesDir()
{
	auto context = obsAndroidAppContext();
	if (!context.isValid()) {
		return {};
	}
	auto file =
		context.callObjectMethod("getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;", jstring(nullptr));
	return file.isValid() ? file.callObjectMethod("getAbsolutePath", "()Ljava/lang/String;").toString() : QString();
}

// Android GPUs share physical memory with the rest of the system. Leave the
// system's low-memory threshold intact while the old model is still live.
qint64 textureBudget()
{
	auto context = obsAndroidAppContext();
	if (!context.isValid())
		return -1;
	auto service = QJniObject::fromString(QStringLiteral("activity"));
	auto manager = context.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
						service.object<jstring>());
	QJniObject info("android/app/ActivityManager$MemoryInfo");
	if (!manager.isValid() || !info.isValid())
		return -1;
	manager.callMethod<void>("getMemoryInfo", "(Landroid/app/ActivityManager$MemoryInfo;)V", info.object());
	const auto available = info.getField<jlong>("availMem");
	const auto threshold = info.getField<jlong>("threshold");
	return available > 0 ? qMax<qint64>(0, available - threshold) : -1;
}

qint64 sessionId()
{
	return QJniObject::callStaticMethod<jlong>(capture, "sessionId", "()J");
}

bool cameraAuthorized()
{
	auto ctx = obsAndroidAppContext();
	return ctx.isValid() &&
	       QJniObject::callStaticMethod<jboolean>("com/obsproject/studio/ObsPermissionHost", "hasCameraPermission",
						      "(Landroid/content/Context;)Z", ctx.object());
}

void setCaptureRecording(bool projected)
{
	QJniObject::callStaticMethod<void>(capture, "setRecording", "(Z)V", jboolean(projected));
}

bool capturing()
{
	return QJniObject::callStaticMethod<jboolean>(capture, "isActive", "()Z");
}

QString captureStatus()
{
	QString text = QJniObject::callStaticObjectMethod(capture, "status", "()Ljava/lang/String;").toString();
	QString state = QJniObject::callStaticObjectMethod(analyzer, "status", "()Ljava/lang/String;").toString();
	return state.isEmpty() ? text : text + QStringLiteral(" · ") + state;
}

bool startCapture(bool diagnostic, bool balanced, bool gpu, const QString &model, bool calibration)
{
	if (capturing()) {
		return false;
	}
	if (!diagnostic) {
		auto key = QJniObject::fromString(model);
		QJniObject::callStaticMethod<void>(analyzer, "configure", "(Ljava/lang/String;ZZ)V",
						   key.object<jstring>(), jboolean(calibration), jboolean(gpu));
	}
	auto activity = obsAndroidActivity();
	return activity.isValid() &&
	       QJniObject::callStaticMethod<jboolean>(capture, "start", "(Landroid/app/Activity;ZZ)Z",
						      activity.object(), jboolean(diagnostic), jboolean(balanced));
}

bool latestFace(Signals &values)
{
	auto result = QJniObject::callStaticObjectMethod(analyzer, "latest", "()[F");
	if (!result.isValid()) {
		return false;
	}
	QJniEnvironment env;
	auto array = result.object<jfloatArray>();
	if (env->GetArrayLength(array) != jsize(values.size())) {
		return false;
	}
	env->GetFloatArrayRegion(array, 0, jsize(values.size()), values.data());
	return !env.checkAndClearExceptions();
}

void stopCapture()
{
	QJniObject::callStaticMethod<void>(capture, "stop", "()V");
}

bool projectionAvailable()
{
	return QJniObject::callStaticMethod<jboolean>(projection, "hasProjection", "()Z");
}

void requestProjection()
{
	auto ctx = obsAndroidAppContext();
	QJniObject::callStaticMethod<jint>(projection, "requestConsent", "(Landroid/content/Context;)I", ctx.object());
}

void releaseProjection()
{
	auto reason = QJniObject::fromString(QStringLiteral("面捕录制已结束"));
	QJniObject::callStaticMethod<jboolean>(projection, "stopProjection", "(Ljava/lang/String;)Z", reason.object());
}
} // namespace live2d
