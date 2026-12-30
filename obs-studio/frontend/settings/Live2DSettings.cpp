/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <utility/Live2DAndroid.hpp>
#include <utility/Live2DRenderer.hpp>
#include <obs.hpp>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QGroupBox>
#include <QThreadPool>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrentRun>
#include <utility>

namespace live2d {
namespace {
QThreadPool workers;
QString loadError;
bool recording = false;
bool initialized = false;

QSettings preferences()
{
	return QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/live2d.ini",
			 QSettings::IniFormat);
}

QString profile(const QString &path)
{
	return "models/" + QString::fromLatin1(path.toUtf8().toHex()) + "/";
}

QString title()
{
	auto s = preferences();
	auto name = s.value("name").toString();
	if (name.isEmpty()) {
		return QStringLiteral("未选择");
	}
	return loadError.isEmpty() ? name : name + QStringLiteral(" · 请重新选择");
}

bool containsAvatar(obs_scene_t *scene)
{
	bool found = false;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *opaque) {
			auto source = obs_sceneitem_get_source(item);
			auto group = obs_sceneitem_group_get_scene(item);
			auto &result = *static_cast<bool *>(opaque);
			result = qstrcmp(obs_source_get_id(source), sourceId) == 0 || (group && containsAvatar(group));
			return !result;
		},
		&found);
	return found;
}

QString addToScene()
{
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	auto scene = obs_scene_from_source(current);
	obs_video_info video{};
	if (!scene || !obs_get_video_info(&video)) {
		return QStringLiteral("无法读取场景");
	}
	if (containsAvatar(scene)) {
		return QStringLiteral("当前场景已有虚拟人物");
	}
	OBSSourceAutoRelease source = obs_source_create(sourceId, "Live2D", nullptr, nullptr);
	auto item = source ? obs_scene_add(scene, source) : nullptr;
	if (!item) {
		return QStringLiteral("添加来源失败");
	}
	vec2 pos, scale;
	const float factor = 0.38f * std::min(video.base_height, video.base_width) / canvas;
	vec2_set(&scale, factor, factor);
	vec2_set(&pos, video.base_width * .98f, video.base_height * .98f);
	obs_sceneitem_set_alignment(item, OBS_ALIGN_RIGHT | OBS_ALIGN_BOTTOM);
	obs_sceneitem_set_scale(item, &scale);
	obs_sceneitem_set_pos(item, &pos);
	obs_sceneitem_set_order(item, OBS_ORDER_MOVE_TOP);
	obs_frontend_save();
	return QStringLiteral("已添加到当前场景右下角");
}

class Checker final : public QWidget {
public:
	QImage frame;
	int zoom = 100;

	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		for (int y = 0; y < height(); y += 12) {
			for (int x = 0; x < width(); x += 12) {
				p.fillRect(x, y, 12, 12, (x / 12 + y / 12) % 2 ? QColor("#58616d") : QColor("#414954"));
			}
		}
		int side = qMin(width(), height()) * zoom / 100;
		if (!frame.isNull()) {
			p.drawImage(QRect((width() - side) / 2, (height() - side) / 2, side, side), frame);
		}
	}
};

template<typename Job, typename Callback> void run(QWidget *parent, Job job, Callback callback)
{
	using Result = decltype(job());
	auto *watch = new QFutureWatcher<Result>(parent);
	QObject::connect(watch, &QFutureWatcher<Result>::finished, parent, [watch, callback] {
		watch->deleteLater();
		callback(watch->result());
	});
	watch->setFuture(QtConcurrent::run(&workers, job));
}

class Picker final : public QDialog {
	QLabel *location, *feedback, *camera, *status;
	QListWidget *list;
	QPushButton *commit, *add, *diagnose, *calibrate, *copyPath;
	QCheckBox *track, *balanced, *gpu;
	QComboBox *expression;
	QList<QComboBox *> bindings;
	Checker *preview;
	Scan catalog;
	unsigned scanEpoch = 0;
	Model selected;
	unsigned request = 0;
	bool test = false;
	qint64 ownCapture = 0;

	void message(const QString &text)
	{
		feedback->setText(text);
		status->setText(text.section('\n', 0, 0));
	}

	QString itemText(const Model &m, bool active) const
	{
		return QStringLiteral("%1  %2%3\n%4 · %5 张贴图 · 最大 %6 × %7")
			.arg(m.name, QFileInfo(m.corePath).fileName(),
			     active ? QStringLiteral("  ✓ 使用中") : m.valid() ? QString() : QStringLiteral("  ⚠"))
			.arg(QFileInfo(m.manifestPath).fileName())
			.arg(m.textures.size())
			.arg(m.maxWidth())
			.arg(m.maxHeight());
	}

	void resetPreview()
	{
		if (request) {
			newRequest();
		}
		request = 0;
		preview->frame = {};
		preview->update();
		commit->setEnabled(false);
		expression->clear();
		for (auto *combo : bindings) {
			combo->clear();
		}
	}

	void rescan()
	{
		resetPreview();
		selected = {};
		test = false;
		add->setEnabled(hasAvatar());
		list->clear();
		copyPath->setEnabled(false);
		location->clear();
		message(QStringLiteral("正在扫描…"));
		const auto dir = filesDir();
		const auto ticket = ++scanEpoch;
		run(
			this, [dir] { return scan(dir); },
			[this, ticket](const Scan &data) {
				if (scanEpoch != ticket) {
					return;
				}
				catalog = data;
				location->setText(data.root);
				copyPath->setEnabled(!data.root.isEmpty());
				auto saved = preferences();
				const auto path = saved.value("manifest").toString();
				const auto core = saved.value("core").toString();
				const bool loaded = hasModel();
				bool matched = false;
				for (const auto &m : data.models) {
					bool active = !path.isEmpty() && m.relativePath == path &&
						      m.relativeCore == core && m.valid() && loaded;
					matched |= active;
					list->addItem(itemText(m, active));
				}
				QString result = data.error;
				if (result.isEmpty() && !path.isEmpty() && !matched) {
					result = loadError.isEmpty() ? QStringLiteral("原模型不可用，请重新选择")
								     : loadError;
				}
				if (result.isEmpty()) {
					result =
						data.models.isEmpty()
							? QStringLiteral(
								  "示例目录：角色名/\n  avatar.moc3\n  avatar.model3.json\n  textures/high/texture_00.png")
							: QStringLiteral("选择模型检查首帧，预览无需摄像头");
				}
				if (!request) {
					feedback->setText(result);
					status->setText(!data.error.isEmpty() || (!path.isEmpty() && !matched)
								? result.section('\n', 0, 0)
								: hasAvatar() ? QStringLiteral("正在使用 · ") + title()
									      : QStringLiteral("请选择模型或透明测试图"));
				}
			});
	}

	void select(Model model, bool marker)
	{
		resetPreview();
		request = newRequest();
		selected = model;
		test = marker;
		add->setEnabled(false);
		if (marker)
			list->clearSelection();
		if (!marker && !model.valid()) {
			message(model.errors.join('\n'));
			return;
		}
		const auto ticket = request;
		const auto dir = filesDir();
		const bool quality = balanced->isChecked();
		const auto bytes = model.textureBytes();
		message(marker ? QStringLiteral("正在生成透明测试图…")
			       : QStringLiteral("正在加载 %1 张贴图（约 %2 MiB）并渲染首帧…")
					 .arg(model.textures.size())
					 .arg((bytes + 1048575) / 1048576));
		run(
			this,
			[=] {
				return prepare(ticket,
					       marker ? Model{}
						      : revalidate(dir, model.relativePath, model.relativeCore),
					       marker, quality);
			},
			[this, ticket](const Preview &p) {
				if (ticket != request) {
					return;
				}
				preview->frame = p.image;
				preview->update();
				if (!p.error.isEmpty() || p.image.isNull()) {
					message(p.error.isEmpty() ? QStringLiteral("渲染失败") : p.error);
					return;
				}
				auto s = preferences();
				auto prefix = profile(selected.relativePath);
				auto ids = s.value(prefix + "bindings").toStringList();
				for (int i = 0; i < bindings.size(); ++i) {
					auto combo = bindings[i];
					combo->addItem(QStringLiteral("禁用"));
					combo->addItems(p.parameters);
					combo->setCurrentIndex(qMax(0, combo->findText(ids.value(i, channels[i]))));
				}
				expression->addItem(QStringLiteral("关闭"));
				expression->addItems(p.expressions);
				expression->setCurrentIndex(qBound(0, s.value(prefix + "expression", 0).toInt(),
								   int(p.expressions.size())));
				message(test ? QStringLiteral("透明测试图已就绪，点击「确认应用」")
						       : QStringLiteral("首帧已生成，点击「确认应用」或调整参数绑定"));
				commit->setEnabled(true);
			});
	}

	void save()
	{
		QStringList ids;
		for (auto combo : bindings) {
			ids << (combo->currentIndex() > 0 ? combo->currentText() : QString());
		}
		int exp = expression->currentIndex();
		if (capturing()) {
			message(QStringLiteral("请先停止采集再应用模型"));
			return;
		}
		if (!apply(request, ids, exp)) {
			commit->setEnabled(false);
			message(QStringLiteral("预览已失效，请重新选择模型"));
			return;
		}
		auto s = preferences();
		s.setValue("name", test ? QStringLiteral("透明测试图") : selected.name);
		s.setValue("marker", test);
		s.setValue("manifest", selected.relativePath);
		s.setValue("core", selected.relativeCore);
		s.setValue("balanced", balanced->isChecked());
		auto prefix = profile(selected.relativePath);
		s.setValue(prefix + "bindings", ids);
		s.setValue(prefix + "expression", exp);
		if (test) {
			track->setChecked(false);
		}
		s.sync();
		loadError.clear();
		request = 0;
		commit->setEnabled(false);
		add->setEnabled(true);
		for (int i = 0; i < list->count(); ++i) {
			const auto &model = catalog.models.at(i);
			list->item(i)->setText(itemText(model, !test && model.relativePath == selected.relativePath &&
								 model.relativeCore == selected.relativeCore));
		}
		if (s.status() != QSettings::NoError) {
			message(QStringLiteral("模型已应用，但配置保存失败，重启后请重新选择"));
			return;
		}
		message(QStringLiteral("已应用 · %1。已有来源已更新，首次使用请添加到当前场景。")
				.arg(s.value("name").toString()));
	}

	void toggle(bool diagnostic)
	{
		if (capturing()) {
			if (ownCapture && ownCapture == sessionId()) {
				stopCapture();
			}
			ownCapture = 0;
			return;
		}
		ownCapture = startCapture(diagnostic, balanced->isChecked(), gpu->isChecked(),
					  preferences().value("manifest").toString(), !diagnostic)
				     ? sessionId()
				     : 0;
	}

public:
	explicit Picker(QWidget *parent) : QDialog(parent)
	{
		setWindowTitle(QStringLiteral("Live2D 模型选择"));
		resize(parent ? parent->window()->size() : QSize(800, 520));
		auto *root = new QVBoxLayout(this);
		auto *area = new QScrollArea;
		area->setWidgetResizable(true);
		root->addWidget(area);
		auto *body = new QWidget;
		area->setWidget(body);
		auto *layout = new QVBoxLayout(body);
		auto label = [&](QString text) {
			auto *l = new QLabel(text);
			l->setTextFormat(Qt::PlainText);
			l->setWordWrap(true);
			l->setMinimumWidth(0);
			l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
			layout->addWidget(l);
			return l;
		};
		auto button = [](QBoxLayout *row, QString text) {
			auto *b = new QPushButton(text);
			b->setAutoDefault(false);
			row->addWidget(b);
			return b;
		};
		label(cubismAvailable() ? QStringLiteral("Cubism Native 已就绪 · 请选择本地模型")
					: QStringLiteral("此安装包不含 Cubism Core，仅支持文件检查、透明测试图和相机验证。"));
		location = label({});
		auto *actions = new QHBoxLayout;
		layout->addLayout(actions);
		copyPath = button(actions, QStringLiteral("复制路径"));
		auto *refresh = button(actions, QStringLiteral("重新扫描"));
		auto *marker = button(actions, QStringLiteral("透明测试图"));
		connect(copyPath, &QPushButton::clicked, this,
			[this] { QGuiApplication::clipboard()->setText(location->text()); });
		connect(refresh, &QPushButton::clicked, this, &Picker::rescan);
		connect(marker, &QPushButton::clicked, this, [this] { select({}, true); });
		label(QStringLiteral("贴图宽、高均须为 4096 至 8192 像素。卸载或清除数据前请备份模型。"));
		list = new QListWidget;
		list->setMinimumHeight(112);
		list->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
		layout->addWidget(list);
		connect(list, &QListWidget::itemClicked, this,
			[this](QListWidgetItem *item) { select(catalog.models.at(list->row(item)), false); });
		feedback = label({});
		preview = new Checker;
		preview->setMinimumHeight(190);
		layout->addWidget(preview);
		auto *zoom = new QSlider(Qt::Horizontal);
		zoom->setRange(50, 400);
		zoom->setValue(100);
		layout->addWidget(zoom);
		connect(zoom, &QSlider::valueChanged, this, [this](int value) {
			preview->zoom = value;
			preview->update();
		});
		auto *params = new QGroupBox(QStringLiteral("参数绑定与表情"));
		auto *form = new QFormLayout(params);
		for (auto id : channels) {
			auto combo = new QComboBox;
			bindings << combo;
			form->addRow(QString::fromLatin1(id), combo);
		}
		expression = new QComboBox;
		form->addRow(QStringLiteral("锁定表情"), expression);
		params->hide();
		auto *expand = button(layout, QStringLiteral("展开 / 收起参数绑定与表情"));
		connect(expand, &QPushButton::clicked, params, [params] { params->setVisible(params->isHidden()); });
		layout->addWidget(params);
		balanced = new QCheckBox(QStringLiteral("均衡模式 · 640×480 面捕 / 768 人物纹理（重新应用生效）"));
		balanced->setChecked(preferences().value("balanced", false).toBool());
		layout->addWidget(balanced);
		connect(balanced, &QCheckBox::toggled, this, [this] {
			if (test || selected.valid()) {
				select(selected, test);
			}
		});
		// Keep the current action and the first line of any error visible on short landscape screens.
		status = new QLabel;
		status->setObjectName(QStringLiteral("live2dStatus"));
		status->setTextFormat(Qt::PlainText);
		status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		root->addWidget(status);
		auto *footer = new QHBoxLayout;
		root->addLayout(footer);
		auto *back = button(footer, QStringLiteral("返回"));
		add = button(footer, QStringLiteral("添加到当前场景"));
		commit = button(footer, QStringLiteral("确认应用"));
		commit->setDefault(true);
		connect(back, &QPushButton::clicked, this, &QDialog::reject);
		connect(commit, &QPushButton::clicked, this, &Picker::save);
		connect(add, &QPushButton::clicked, this, [this] { message(addToScene()); });
		track = new QCheckBox(QStringLiteral("录制时开启面捕"));
		gpu = new QCheckBox(QStringLiteral("使用 GPU 推理（默认 CPU）"));
		for (const auto &entry : {std::make_pair(track, "track"), std::make_pair(gpu, "gpu")}) {
			layout->addWidget(entry.first);
			entry.first->setChecked(preferences().value(entry.second, false).toBool());
			connect(entry.first, &QCheckBox::toggled, this,
				[key = entry.second](bool on) { preferences().setValue(key, on); });
		}
		connect(track, &QCheckBox::toggled, this, [](bool on) {
			if (!on && recording) {
				stopCapture();
			}
		});
		label(QStringLiteral(
			"推理文件放在 Live2DModels 的上一级目录，文件名为 face_landmarker.task。校准和后台验证会使用前摄，返回时停止。"));
		camera = label({});
		calibrate = button(layout, QStringLiteral("校准当前模型"));
		diagnose = button(layout, QStringLiteral("无模型后台相机验证"));
		connect(diagnose, &QPushButton::clicked, this, [this] { toggle(true); });
		connect(calibrate, &QPushButton::clicked, this, [this] { toggle(false); });
		auto *timer = new QTimer(this);
		auto updateStatus = [this] {
			const bool busy = capturing();
			if (ownCapture != sessionId()) {
				ownCapture = 0;
			}
			camera->setText(captureStatus());
			diagnose->setText(busy && ownCapture ? QStringLiteral("停止采集")
							     : QStringLiteral("无模型后台相机验证"));
			diagnose->setEnabled(!recording && (!busy || ownCapture));
			calibrate->setEnabled(!recording && !busy && hasModel());
			track->setEnabled(hasModel() || track->isChecked());
		};
		connect(timer, &QTimer::timeout, this, updateStatus);
		timer->start(350);
		updateStatus();
		rescan();
	}
	~Picker() override
	{
		if (request) {
			newRequest();
		}
		if (ownCapture && ownCapture == sessionId()) {
			stopCapture();
		}
	}
};
} // namespace

void initialize(QWidget *main)
{
	registerSource();
	initialized = true;
	workers.setMaxThreadCount(1);
	// Prepare the drop folder even on a fresh install. External storage can become
	// available again while OBS is in the background, so resolve its path anew.
	const auto prepareStorage = [](const QString &dir) {
		workers.start([dir] {
			const auto error = ensureModelDirectory(dir);
			if (!error.isEmpty())
				blog(LOG_WARNING, "[Live2D] %s", qUtf8Printable(error));
		});
	};
	const auto dir = filesDir();
	prepareStorage(dir);
	QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged, main,
			 [prepareStorage](Qt::ApplicationState state) {
				 if (initialized && state == Qt::ApplicationActive)
					 prepareStorage(filesDir());
			 });

	auto s = preferences();
	const auto path = s.value("manifest").toString();
	const auto core = s.value("core").toString();
	const bool marker = s.value("marker").toBool();
	if (path.isEmpty() && !marker) {
		return;
	}
	const bool balanced = s.value("balanced").toBool();
	const auto ticket = newRequest();
	run(
		main, [=] { return prepare(ticket, marker ? Model{} : revalidate(dir, path, core), marker, balanced); },
		[ticket, path](const Preview &p) {
			if (!initialized) {
				return;
			}
			auto s = preferences();
			if (path != s.value("manifest").toString()) {
				return;
			}
			if (!p.error.isEmpty()) {
				loadError = p.error;
				blog(LOG_WARNING, "[Live2D] %s", qUtf8Printable(loadError));
			} else if (!p.image.isNull()) {
				const auto prefix = profile(path);
				apply(ticket, s.value(prefix + "bindings").toStringList(),
				      s.value(prefix + "expression").toInt());
			}
		});
}

void openPicker(QWidget *parent)
{
	if (!parent)
		parent = QApplication::activeModalWidget();
	Picker dialog(parent ? parent : QApplication::activeWindow());
	dialog.exec();
}

void addSettingsRow(QWidget *parent, QFormLayout *form, QHBoxLayout *mainLayout, QListWidget *pages)
{
	auto *row = new QPushButton(title(), parent);
	row->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	row->setAutoDefault(false);
	form->insertRow(0, QStringLiteral("Live2D 模型选择"), row);

	// Keep page indices intact. The shortcut stays visible above the scrolling page list.
	auto *nav = new QVBoxLayout;
	mainLayout->removeWidget(pages);
	mainLayout->insertLayout(0, nav);
	auto *shortcut = new QPushButton;
	shortcut->setObjectName(QStringLiteral("live2dPickerShortcut"));
	shortcut->setAutoDefault(false);
	shortcut->setMaximumWidth(pages->maximumWidth());
	shortcut->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	nav->addWidget(shortcut);
	nav->addWidget(pages, 1);
	auto refresh = [row, shortcut] {
		const auto name = title();
		row->setText(name);
		const auto caption = shortcut->fontMetrics().elidedText(name, Qt::ElideRight,
								      shortcut->maximumWidth() - 32);
		shortcut->setText(QStringLiteral("Live2D 模型选择\n") + caption);
	};
	refresh();
	auto open = [pages, refresh] {
		openPicker(pages->window());
		refresh();
	};
	QObject::connect(row, &QPushButton::clicked, parent, open);
	QObject::connect(shortcut, &QPushButton::clicked, parent, open);
}

QString startRecording()
{
	auto s = preferences();
	if (!s.value("track").toBool()) {
		return {};
	}
	struct Sources {
		bool avatar = false;
		bool screen = false;
	} sources;
	obs_enum_sources(
		[](void *opaque, obs_source_t *source) {
			if (obs_source_active(source) && !obs_source_removed(source)) {
				auto &active = *static_cast<Sources *>(opaque);
				const auto id = obs_source_get_id(source);
				active.avatar |= qstrcmp(id, sourceId) == 0;
				active.screen |= qstrcmp(id, "android_screen_capture") == 0;
			}
			return true;
		},
		&sources);
	if (!sources.avatar) {
		return {};
	}
	if (!hasModel()) {
		return QStringLiteral("请先在设置中应用可用模型，或关闭面捕");
	}
	if (!sources.screen) {
		return QStringLiteral("请在当前场景添加并显示屏幕捕获源");
	}
	if (capturing()) {
		return QStringLiteral("请先结束校准或相机验证");
	}
	const auto dir = filesDir();
	if (dir.isEmpty()) {
		return QStringLiteral("外部存储不可用，请重试");
	}
	const QFileInfo task(dir + "/face_landmarker.task");
	if (!task.isFile() || !task.isReadable() || task.size() == 0 || task.size() > 64LL * 1024 * 1024) {
		return QStringLiteral("请先离线放入有效的推理文件：") + task.absoluteFilePath();
	}
	if (!projectionAvailable()) {
		requestProjection();
		return QStringLiteral("请完成屏幕捕获授权后再次开始录制");
	}
	if (!startCapture(false, s.value("balanced").toBool(), s.value("gpu").toBool(), s.value("manifest").toString(),
			  false)) {
		auto error = captureStatus();
		return error.isEmpty() ? QStringLiteral("请从 OBS 前台启动相机") : error;
	}
	recording = true;
	return {};
}

bool recordingWithFace()
{
	return recording;
}

bool projectionLost()
{
	return recording && !projectionAvailable();
}

void stopRecording()
{
	if (!recording) {
		return;
	}
	recording = false;
	stopCapture();
	if (!obs_frontend_streaming_active() && !obs_frontend_replay_buffer_active() && projectionAvailable()) {
		releaseProjection();
	}
}

void shutdown()
{
	if (!initialized) {
		return;
	}
	initialized = false;
	stopCapture();
	workers.waitForDone();
	releaseRenderer();
}
} // namespace live2d
