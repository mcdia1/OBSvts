/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <QList>
#include <QStringList>

namespace live2d {

struct Texture {
	QString path;
	int width = 0;
	int height = 0;
};

struct Model {
	QString name;
	QString folderPath;
	QString corePath;
	QString manifestPath;
	// Relative to getExternalFilesDir(null). Keep both to detect a redirected manifest.
	QString relativePath;
	QString relativeCore;
	QList<Texture> textures; // FileReferences.Textures order, including invalid slots
	QStringList errors;

	// Structural validation only. Cubism and the GPU must still accept the model.
	bool valid() const { return errors.isEmpty() && !relativePath.isEmpty() && !textures.isEmpty(); }
	int maxWidth() const;
	int maxHeight() const;
	// Returns an empty string for paths outside the model folder or through a symlink.
	QString resourcePath(const QString &reference) const;
};

struct Scan {
	QString root;
	QString error;
	QList<Model> models;
};

// Blocking filesystem operations. Run on a worker and pass values back to the UI.
// Create just the model directory without scanning model files. Empty string on success.
QString ensureModelDirectory(const QString &filesDir);
Scan scan(const QString &filesDir);
Model revalidate(const QString &filesDir, const QString &relativePath, const QString &relativeCore = {});

} // namespace live2d
