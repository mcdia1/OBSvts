/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <QString>
class QWidget;
class QFormLayout;
class QHBoxLayout;
class QListWidget;

namespace live2d {
QString filesDir();
qint64 textureBudget();
QString captureStatus();
bool capturing();
bool cameraAuthorized();
void setCaptureRecording(bool projected);
qint64 sessionId();
bool startCapture(bool diagnostic, bool balanced, bool gpu, const QString &model, bool calibration);
void stopCapture();
bool projectionAvailable();
void requestProjection();
void releaseProjection();

void initialize(QWidget *main);
void openPicker(QWidget *parent = nullptr);
void addSettingsRow(QWidget *parent, QFormLayout *form, QHBoxLayout *mainLayout, QListWidget *pages);
QString startRecording();
void stopRecording();
bool projectionLost();
bool recordingWithFace();
void shutdown();
} // namespace live2d
