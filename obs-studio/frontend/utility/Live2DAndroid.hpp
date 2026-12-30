/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <QString>
class QWidget;
class QFormLayout;

namespace live2d {
QString filesDir();
QString captureStatus();
bool capturing();
qint64 sessionId();
bool startCapture(bool diagnostic, bool balanced, bool gpu, const QString &model, bool calibration);
void stopCapture();
bool projectionAvailable();
void requestProjection();
void releaseProjection();

void initialize(QWidget *main);
void addSettingsRow(QWidget *parent, QFormLayout *form);
QString startRecording();
void stopRecording();
bool projectionLost();
bool recordingWithFace();
void shutdown();
} // namespace live2d
