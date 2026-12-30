/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DModels.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>

#include <cassert>
#include <cstdio>

using namespace live2d;

static void writeFile(const QString &path, const QByteArray &bytes)
{
	assert(QDir().mkpath(QFileInfo(path).absolutePath()));
	QFile file(path);
	assert(file.open(QIODevice::WriteOnly));
	assert(file.write(bytes) == bytes.size());
}

// Deliberately omit IDAT and IEND. The catalog must read only the header, never decode pixels.
static QByteArray pngHeader(quint32 width, quint32 height)
{
	auto data = QByteArray::fromHex("89504e470d0a1a0a0000000d494844520000000000000000080600000000000000");
	qToBigEndian(width, data.data() + 16);
	qToBigEndian(height, data.data() + 20);
	return data;
}

static QByteArray manifest(const QString &core, const QJsonArray &textures, QJsonObject refs = {})
{
	refs.insert("Moc", core);
	refs.insert("Textures", textures);
	return QJsonDocument(QJsonObject{{"FileReferences", refs}}).toJson();
}

static void storage()
{
	assert(!ensureModelDirectory({}).isEmpty());
	assert(!scan({}).error.isEmpty());
	assert(!scan("relative").error.isEmpty());
	QTemporaryDir tmp;
	const auto files = tmp.path();
	const auto root = files + "/Live2DModels";
	writeFile(root, "file in place of folder");
	assert(!ensureModelDirectory(files).isEmpty() && QFileInfo(root).isFile());
	assert(!scan(files).error.isEmpty());
	assert(QFile::remove(root));
	assert(QFile::link(files, root));
	assert(!ensureModelDirectory(files).isEmpty() && QFileInfo(root).isSymLink());
	assert(QFile::remove(root));
	assert(ensureModelDirectory(files).isEmpty() && QDir(root).exists());
	assert(scan(files).models.isEmpty());
	assert(QDir(root).exists());
	writeFile(root + "/ignored.moc3", "MOC3");
	writeFile(root + "/sample/texture.png", pngHeader(2048, 2048));
	assert(scan(files).models.isEmpty());
	writeFile(root + "/sample/model.moc3", "MOC3");
	assert(ensureModelDirectory(files).isEmpty());
	writeFile(root + "/sample/model.cdi3.json", "{}");
	auto catalog = scan(files);
	assert(catalog.models.size() == 1 && !catalog.models.first().valid());
	assert(catalog.models.first().errors.join("").contains(".model3.json"));
	writeFile(root + "/sample/model.model3.json", "{bad json");
	catalog = scan(files);
	assert(catalog.models.size() == 1 && !catalog.models.first().valid());
	assert(catalog.models.first().errors.join("").contains("Moc"));
}

static void layout()
{
	QTemporaryDir tmp;
	const auto files = tmp.path();
	const auto folder = files + "/Live2DModels/样例 甲/";
	const auto core = QStringLiteral("测试 01.moc3");
	const auto primary = folder + "测试 01.model3.json";
	const auto atlas0 = QStringLiteral("格式.4096/z.png");
	const auto atlas1 = QStringLiteral("格式.4096/a.png");
	writeFile(folder + core, "MOC3");
	writeFile(folder + atlas0, pngHeader(4096, 4096));
	writeFile(folder + atlas1, pngHeader(4096, 4096));
	writeFile(folder + "格式.2048/a.png", pngHeader(2048, 2048));
	writeFile(primary, manifest(core, {atlas0, atlas1}));
	const auto catalog = scan(files);
	assert(catalog.error.isEmpty() && catalog.models.size() == 1);
	const auto model = catalog.models.first();
	assert(model.name == "样例 甲" && model.valid());
	assert(model.corePath == folder + core && model.manifestPath == primary);
	assert(model.relativePath == "Live2DModels/样例 甲/测试 01.model3.json");
	assert(model.relativeCore == "Live2DModels/样例 甲/测试 01.moc3");
	assert(model.textures.size() == 2 && model.textures.at(0).path == folder + atlas0);
	assert(model.textures.at(1).path == folder + atlas1);
	assert(model.maxWidth() == 4096 && model.maxHeight() == 4096);
	const auto reload = [&] { return revalidate(files, model.relativePath, model.relativeCore); };
	assert(reload().valid());
	assert(QFile::remove(folder + atlas1));
	const auto missing = reload();
	assert(!missing.valid() && missing.textures.size() == 2);
	assert(missing.errors.first().contains("[1]") && missing.errors.first().contains(folder + atlas1));
	writeFile(folder + "textures/high/a.png", pngHeader(8192, 4096));
	writeFile(primary, manifest(core, {"textures/high/a.png"}));
	assert(reload().valid() && reload().maxWidth() == 8192 && reload().maxHeight() == 4096);
	writeFile(folder + "a.model3.json", manifest("./" + core, {atlas0}));
	writeFile(folder + "alt/options.model3.json", manifest("../" + core, {"../" + atlas0}));
	writeFile(folder + "额外.moc3", "MOC3");
	writeFile(folder + "other.model3.json", manifest("额外.moc3", {atlas0}));
	const auto alternatives = scan(files).models;
	assert(alternatives.size() == 4 && alternatives.first().manifestPath == primary);
	for (const auto &item : alternatives)
		assert(item.valid() && revalidate(files, item.relativePath, item.relativeCore).valid());
	writeFile(primary, manifest("额外.moc3", {atlas0}));
	assert(!reload().valid());
	assert(QFile::remove(primary));
	assert(!reload().valid()); // Do not fall back to another manifest.
}

static void sizeLimits()
{
	QTemporaryDir tmp;
	const auto folder = tmp.path() + "/Live2DModels/demo/";
	writeFile(folder + "core.moc3", "MOC3");
	writeFile(folder + "model.model3.json", manifest("core.moc3", {"a.png"}));
	const auto check = [&](int width, int height, bool expected) {
		writeFile(folder + "a.png", pngHeader(width, height));
		const auto model = scan(tmp.path()).models.first();
		assert(model.valid() == expected);
		assert(revalidate(tmp.path(), model.relativePath, model.relativeCore).valid() == expected);
		if (width && height)
			assert(model.maxWidth() == width && model.maxHeight() == height);
		if (!expected) {
			const auto error = model.errors.first();
			assert(error.contains(QStringLiteral("%1×%2").arg(width).arg(height)));
			assert(error.contains(folder + "a.png"));
			if (width && height)
				assert(error.contains("4096") && error.contains("8192"));
		}
	};
	check(4096, 4096, true);
	check(4096, 8192, true);
	check(8192, 4096, true);
	check(5000, 7001, true);
	check(8192, 8192, true);
	check(4095, 4096, false);
	check(8192, 4095, false);
	check(8193, 8192, false);
	check(4096, 8193, false);
	check(0, 4096, false);
	writeFile(folder + "a.png", "not a PNG");
	assert(!scan(tmp.path()).models.first().valid());
	writeFile(folder + "a.png", pngHeader(4096, 4096));
	writeFile(folder + "core.moc3", "junk");
	assert(!scan(tmp.path()).models.first().valid());
}

static void mixedSizes()
{
	QTemporaryDir tmp;
	const auto folder = tmp.path() + "/Live2DModels/demo/";
	writeFile(folder + "core.moc3", "MOC3");
	writeFile(folder + "core.model3.json", manifest("core.moc3", {"a.png", "b.png", "c.png"}));
	writeFile(folder + "a.png", pngHeader(8192, 8192));
	writeFile(folder + "b.png", pngHeader(4096, 4096));
	writeFile(folder + "c.png", pngHeader(6144, 8192));
	const auto model = scan(tmp.path()).models.first();
	assert(model.valid() && model.textures.size() == 3);
	// The largest atlas still fits. A smaller invalid slot must block the whole candidate.
	writeFile(folder + "b.png", pngHeader(2048, 4096));
	const auto invalid = scan(tmp.path()).models.first();
	assert(!invalid.valid() && invalid.maxWidth() == 8192 && invalid.maxHeight() == 8192);
	assert(invalid.errors.size() == 1 && invalid.errors.first().contains("[1]"));
	assert(invalid.errors.first().contains("2048×4096") && invalid.errors.first().contains(folder + "b.png"));
	const auto restored = revalidate(tmp.path(), model.relativePath, model.relativeCore);
	assert(!restored.valid() && restored.errors == invalid.errors);
}

static void containment()
{
	QTemporaryDir tmp;
	const auto files = tmp.path();
	const auto folder = files + "/Live2DModels/demo/";
	const auto sibling = files + "/Live2DModels/demo2/";
	const auto path = folder + "core.model3.json";
	writeFile(folder + "core.moc3", "MOC3");
	writeFile(folder + "a.png", pngHeader(4096, 4096));
	writeFile(sibling + "a.png", pngHeader(4096, 4096));
	assert(QFile::link(sibling, folder + "linked"));
	assert(QFile::link(sibling + "a.png", folder + "file.png"));
	const QStringList unsafe{"../demo2/a.png", sibling + "a.png", "linked/a.png", "file.png", ":/resource",
				 "content://provider/data", "C:\\a.png", QString("a.png") + QChar::Null + ".png"};
	for (const auto &ref : unsafe) {
		writeFile(path, manifest("core.moc3", {ref}));
		const auto models = scan(files).models;
		assert(models.size() == 1 && !models.first().valid() && models.first().textures.first().path.isEmpty());
	}
	writeFile(path, manifest("../demo2/other.moc3", {"a.png"}));
	assert(!scan(files).models.first().valid());
	writeFile(path, manifest("core.moc3", {}));
	assert(!scan(files).models.first().valid());
	writeFile(path, manifest("core.moc3", {"a.png"},
				 {{"Physics", "../demo2/a.png"},
				  {"Motions", QJsonObject{{"Idle", QJsonArray{QJsonObject{{"File", "missing.motion3.json"}}}}}},
				  {"Expressions", QJsonArray{QJsonObject{{"File", "file.png"}}}}}));
	assert(scan(files).models.first().errors.size() == 3);
	writeFile(path, manifest("core.moc3", {"a.png"}));
	assert(!revalidate(files, path).valid());
	assert(!revalidate(files, "Live2DModels/demo2/../demo/core.model3.json").valid());
	assert(!revalidate(files, "Live2DModels/demo/core.moc3").valid());
	assert(!revalidate(files, "../outside.model3.json").valid());
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc, argv);
	storage();
	layout();
	sizeLimits();
	mixedSizes();
	containment();
	std::puts("PASS Live2D catalog: storage, layout, selection, dimensions, containment");
}
