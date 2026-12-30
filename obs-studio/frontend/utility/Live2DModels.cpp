/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DModels.hpp"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QtEndian>

namespace live2d {
namespace {

constexpr qint64 maxManifestBytes = 4 * 1024 * 1024;
const QString manifestSuffix = QStringLiteral(".model3.json");
const QString coreSuffix = QStringLiteral(".moc3");

QString modelRoot(const QString &filesDir, QString &error)
{
	if (filesDir.isEmpty() || !QDir::isAbsolutePath(filesDir) || !QDir(filesDir).exists()) {
		error = QStringLiteral("外部存储不可用，请重试");
		return {};
	}
	const QString root = QDir(filesDir).filePath(QStringLiteral("Live2DModels"));
	if (QFileInfo(root).isSymLink() || !QDir().mkpath(root) || !QDir(root).isReadable())
		error = QStringLiteral("无法创建或读取模型目录：%1").arg(root);
	return root;
}

QString stem(const QString &path, const QString &suffix)
{
	return path.left(path.size() - suffix.size());
}

// Normalize before both validation and reads. Never hand an unchecked raw reference to a loader.
QString resolve(const QString &folder, const QDir &base, const QString &reference)
{
	if (folder.isEmpty() || reference.isEmpty() || reference.contains(QChar::Null) ||
	    reference.contains('\\') || reference.contains(':') || QDir::isAbsolutePath(reference))
		return {};
	const QString path = QDir::cleanPath(base.filePath(reference));
	if (!path.startsWith(folder + '/') || QFileInfo(folder).isSymLink())
		return {};
	QString current = folder;
	const auto parts = path.mid(folder.size() + 1).split('/');
	for (const QString &part : parts) {
		current += '/' + part;
		if (QFileInfo(current).isSymLink())
			return {};
	}
	return path;
}

void validateCore(Model &model)
{
	QFile core(model.corePath);
	if (!QFileInfo(core).isFile() || !core.open(QIODevice::ReadOnly))
		model.errors << QStringLiteral("缺少或无法读取模型核心：%1").arg(model.corePath);
	else if (core.read(4) != "MOC3")
		model.errors << QStringLiteral("无效的 MOC3 文件头：%1").arg(model.corePath);
}

void readTexture(Model &model, const QString &reference)
{
	const qsizetype index = model.textures.size();
	Texture &texture = model.textures.emplaceBack();
	texture.path = model.resourcePath(reference);
	const QString label = QStringLiteral("贴图 [%1] ").arg(index);
	if (texture.path.isEmpty()) {
		model.errors << label + QStringLiteral("路径无效或越界：") + reference;
		return;
	}
	QFile image(texture.path);
	if (!QFileInfo(image).isFile() || !image.open(QIODevice::ReadOnly)) {
		model.errors << label + QStringLiteral("缺少或无法读取：") + texture.path;
		return;
	}
	// PNG signature, IHDR length and type, then the IHDR payload and CRC. No pixel decoding here.
	const QByteArray header = image.read(33);
	if (header.size() != 33 || !header.startsWith(QByteArray::fromHex("89504e470d0a1a0a0000000d49484452"))) {
		model.errors << label + QStringLiteral("无效的 PNG 文件头：") + texture.path;
		return;
	}
	const auto width = qFromBigEndian<quint32>(header.constData() + 16);
	const auto height = qFromBigEndian<quint32>(header.constData() + 20);
	if (!width || !height || width > INT_MAX || height > INT_MAX) {
		model.errors << label + QStringLiteral("无效的 PNG 尺寸 %1×%2：").arg(width).arg(height) + texture.path;
		return;
	}
	texture.width = static_cast<int>(width);
	texture.height = static_cast<int>(height);
	if (!supportedTextureSize(texture.width, texture.height)) {
		const auto message = QStringLiteral("%1×%2，宽和高均须在 %3 至 %4 像素之间：")
					     .arg(width)
					     .arg(height)
					     .arg(minTextureSide)
					     .arg(maxTextureSide);
		model.errors << label + message + texture.path;
	}
}

void validateResources(Model &model, const QJsonObject &refs)
{
	const auto check = [&](const QString &key, const QJsonValue &value) {
		const auto ref = value.toString();
		const auto path = model.resourcePath(ref);
		if (path.isEmpty())
			model.errors << key + QStringLiteral(" 路径无效或越界：") + ref;
		else if (!QFileInfo(path).isFile() || !QFileInfo(path).isReadable())
			model.errors << key + QStringLiteral(" 缺少或无法读取：") + path;
	};
	for (const auto key : {"Physics", "Pose", "UserData", "DisplayInfo"}) {
		if (refs.contains(key))
			check(key, refs.value(key));
	}
	const auto checkFiles = [&](const QString &key, const QJsonValue &entries) {
		if (!entries.isArray())
			model.errors << key + QStringLiteral(" 应为数组");
		const auto array = entries.toArray();
		for (const auto item : array) {
			const auto entry = item.toObject();
			check(key, entry.value("File"));
			if (entry.contains("Sound"))
				check("Sound", entry.value("Sound"));
		}
	};
	if (refs.contains("Expressions"))
		checkFiles("Expressions", refs.value("Expressions"));
	if (refs.contains("Motions") && !refs.value("Motions").isObject())
		model.errors << QStringLiteral("Motions 应为对象");
	const auto motions = refs.value("Motions").toObject();
	for (auto it = motions.begin(); it != motions.end(); ++it)
		checkFiles(it.key(), it.value());
}

Model inspect(const QDir &files, const QString &folder, const QString &manifest)
{
	Model model;
	model.folderPath = folder;
	model.name = QFileInfo(folder).fileName();
	model.manifestPath = manifest;
	model.relativePath = files.relativeFilePath(manifest);
	QFile file(manifest);
	if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
		model.errors << QStringLiteral("缺少或无法读取清单：%1").arg(manifest);
		return model;
	}
	const QByteArray data = file.read(maxManifestBytes + 1);
	if (data.size() > maxManifestBytes) {
		model.errors << QStringLiteral("清单超过 4 MiB：%1").arg(manifest);
		return model;
	}
	const auto refs = QJsonDocument::fromJson(data).object().value("FileReferences").toObject();
	const auto moc = refs.value("Moc").toString();
	const auto core = model.resourcePath(moc);
	if (!core.endsWith(coreSuffix, Qt::CaseInsensitive)) {
		model.errors << QStringLiteral("清单缺少有效的 FileReferences.Moc 或路径越界：%1").arg(manifest);
		return model;
	}
	model.corePath = core;
	model.relativeCore = files.relativeFilePath(core);
	validateCore(model);
	const auto textures = refs.value("Textures").toArray();
	if (textures.isEmpty())
		model.errors << QStringLiteral("清单缺少 FileReferences.Textures 数组或内容为空：%1").arg(manifest);
	for (const auto texture : textures)
		readTexture(model, texture.toString());
	validateResources(model, refs);
	return model;
}

void scanFolder(Scan &result, const QDir &files, const QString &folder)
{
	// Keep alternative manifests visible, with the same-stem match first for each core.
	QMap<QString, QList<Model>> byCore;
	QStringList pending{folder};
	while (!pending.isEmpty()) {
		const QDir directory(pending.takeLast());
		const auto entries = directory.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot |
							     QDir::NoSymLinks | QDir::Hidden, QDir::Name);
		for (const QFileInfo &entry : entries) {
			const auto path = entry.absoluteFilePath();
			if (entry.isDir()) {
				pending << path;
			} else if (path.endsWith(coreSuffix, Qt::CaseInsensitive)) {
				byCore[path];
			} else if (path.endsWith(manifestSuffix, Qt::CaseInsensitive)) {
				Model model = inspect(files, folder, path);
				const auto sameName = stem(path, manifestSuffix) + coreSuffix;
				if (model.corePath.isEmpty()) {
					// Keep a malformed same-name manifest attached to its existing core.
					if (!QFileInfo(sameName).isFile() || QFileInfo(sameName).isSymLink())
						continue;
					model.corePath = sameName;
					model.relativeCore = files.relativeFilePath(sameName);
				}
				auto &matches = byCore[model.corePath];
				if (model.corePath == sameName)
					matches.prepend(model);
				else
					matches.append(model);
			}
		}
	}
	for (auto it = byCore.begin(); it != byCore.end(); ++it) {
		if (!it.value().isEmpty()) {
			result.models.append(it.value());
			continue;
		}
		Model model;
		model.name = QFileInfo(folder).fileName();
		model.folderPath = folder;
		model.corePath = it.key();
		model.relativeCore = files.relativeFilePath(model.corePath);
		validateCore(model);
		model.errors << QStringLiteral("未找到引用此核心的 .model3.json 清单，请补齐资源：%1").arg(model.corePath);
		result.models.append(model);
	}
}

} // namespace

int Model::maxWidth() const
{
	int width = 0;
	for (const auto &texture : textures)
		width = qMax(width, texture.width);
	return width;
}

int Model::maxHeight() const
{
	int height = 0;
	for (const auto &texture : textures)
		height = qMax(height, texture.height);
	return height;
}

QString Model::resourcePath(const QString &reference) const
{
	return resolve(folderPath, QFileInfo(manifestPath).dir(), reference);
}

QString ensureModelDirectory(const QString &filesDir)
{
	QString error;
	modelRoot(filesDir, error);
	return error;
}

Scan scan(const QString &filesDir)
{
	Scan result;
	result.root = modelRoot(filesDir, result.error);
	if (!result.error.isEmpty())
		return result;
	const auto folders = QDir(result.root).entryInfoList(
		QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks | QDir::Hidden, QDir::Name);
	for (const auto &folder : folders)
		scanFolder(result, QDir(filesDir), folder.absoluteFilePath());
	return result;
}

Model revalidate(const QString &filesDir, const QString &relativePath, const QString &relativeCore)
{
	QString error;
	const auto root = modelRoot(filesDir, error);
	Model model;
	if (!error.isEmpty()) {
		model.errors << error;
		return model;
	}
	const QDir files(filesDir);
	const auto path = resolve(root, files, relativePath);
	if (!path.endsWith(manifestSuffix, Qt::CaseInsensitive) || files.relativeFilePath(path) != relativePath ||
	    !QDir(root).relativeFilePath(path).contains('/')) {
		model.errors << QStringLiteral("模型路径无效，请重新选择");
		return model;
	}
	const auto folder = QDir(root).filePath(QDir(root).relativeFilePath(path).section('/', 0, 0));
	model = inspect(files, folder, path);
	if (!relativeCore.isEmpty() && relativeCore != model.relativeCore)
		model.errors << QStringLiteral("模型核心路径已改变，请重新选择");
	return model;
}

} // namespace live2d
