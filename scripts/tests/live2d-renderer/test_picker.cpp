/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <utility/Live2DAndroid.hpp>
#include <utility/Live2DRenderer.hpp>
#include <obs.hpp>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QThread>
#include <QSpinBox>
#include <QCheckBox>
#include <QTimer>
#include <QTemporaryDir>
#include <QDialog>
#include <QScrollArea>
#include <QScrollBar>
#include <QLabel>
#include <QFormLayout>
#include <QPushButton>
#include <QListWidget>
#include <cassert>
#include <mutex>
#include <atomic>

// Model selection runs unmodified. Simulate OBS ownership and keep storage in a temporary directory.
void blog(int, const char *, ...) {}
static QString root;
static std::atomic<int> live = 0;
static std::mutex lock;
namespace live2d {
QString filesDir()
{
	return root;
}
bool cameraAuthorized() { return true; }
void setCaptureRecording(bool) {}
bool capturing()
{
	return false;
}
qint64 sessionId()
{
	return 0;
}
bool startCapture(bool, bool, bool, const QString &, bool)
{
	return false;
}
void stopCapture() {}
QString captureStatus()
{
	return "";
}
bool projectionAvailable()
{
	return false;
}
void requestProjection() {}
void releaseProjection() {}
} // namespace live2d
void clickSourcePicker(const obs_source_info &source);
static obs_source_info source;
void obs_register_source_s(const obs_source_info *info, size_t)
{
	source = *info;
}
void obs_enter_graphics()
{
	lock.lock();
}
void obs_leave_graphics()
{
	lock.unlock();
}
gs_texture_t *gs_texture_create(uint32_t, uint32_t, gs_color_format, uint32_t, const uint8_t **, uint32_t)
{
	live++;
	return (gs_texture_t *)new int(1);
}
void gs_texture_destroy(gs_texture_t *t)
{
	live--;
	delete (int *)t;
}
void gs_blend_state_push() {}
void gs_blend_state_pop() {}
void gs_blend_function(gs_blend_type, gs_blend_type) {}
void obs_source_draw(gs_texture_t *, int, int, uint32_t, uint32_t, bool) {}
void obs_enum_sources(bool (*)(void *, obs_source_t *), void *) {}
bool obs_source_active(const obs_source_t *)
{
	return false;
}
bool obs_source_removed(const obs_source_t *)
{
	return false;
}
bool obs_frontend_streaming_active()
{
	return false;
}
bool obs_frontend_replay_buffer_active()
{
	return false;
}
const char *obs_source_get_id(const obs_source_t *)
{
	return "";
}
obs_source_t *obs_frontend_get_current_scene()
{
	return nullptr;
}
obs_scene_t *obs_scene_from_source(const obs_source_t *)
{
	return nullptr;
}
bool obs_get_video_info(obs_video_info *)
{
	return false;
}
obs_source_t *obs_source_create(const char *, const char *, obs_data_t *, obs_data_t *)
{
	return nullptr;
}
void obs_source_release(obs_source_t *) {}
obs_sceneitem_t *obs_scene_add(obs_scene_t *, obs_source_t *)
{
	return nullptr;
}
void obs_sceneitem_set_alignment(obs_sceneitem_t *, uint32_t) {}
void obs_sceneitem_set_scale(obs_sceneitem_t *, const vec2 *) {}
void obs_sceneitem_set_pos(obs_sceneitem_t *, const vec2 *) {}
void obs_sceneitem_set_order(obs_sceneitem_t *, obs_order_movement) {}
void obs_frontend_save() {}
void obs_scene_enum_items(obs_scene_t *, bool (*)(obs_scene_t *, obs_sceneitem_t *, void *), void *) {}
obs_scene_t *obs_sceneitem_group_get_scene(const obs_sceneitem_t *)
{
	return nullptr;
}
obs_source_t *obs_sceneitem_get_source(const obs_sceneitem_t *)
{
	return nullptr;
}
int main(int argc, char **argv)
{
	QTemporaryDir tmp;
	assert(tmp.isValid());
	root = tmp.path();
	qputenv("XDG_CONFIG_HOME", root.toUtf8());
	QApplication app(argc, argv);
	QWidget main;
	main.resize(720, 320);
	QHBoxLayout sidebar(&main);
	auto *pages = new QListWidget;
	pages->addItem("常规");
	sidebar.addWidget(pages);
	QFormLayout layout;
	sidebar.addLayout(&layout);
	live2d::initialize(&main);
	// Neither opening settings nor having a saved model should be necessary.
	const auto waitForModels = [] {
		QElapsedTimer timeout;
		timeout.start();
		while (!QDir(root + "/Live2DModels").exists()) {
			assert(timeout.elapsed() < 3000);
			QThread::msleep(5);
		}
	};
	waitForModels();
	root = tmp.filePath("remounted");
	assert(QDir().mkpath(root));
	app.applicationStateChanged(Qt::ApplicationActive);
	waitForModels();
	live2d::addSettingsRow(&main, &layout, &sidebar, pages);
	auto shortcut = main.findChild<QPushButton *>("live2dPickerShortcut");
	assert(shortcut && shortcut->text().contains("Live2D 模型选择"));
	assert(pages->count() == 1 && sidebar.count() == 2);
	auto row = main.findChild<QPushButton *>();
	assert(row->text() == "未选择");
	QTimer timer;
	int phase = 0;
	QObject::connect(&timer, &QTimer::timeout, [&] {
		auto *modal = app.activeModalWidget();
		if (!modal) {
			return;
		}
		auto get = [&](QString text) -> QPushButton * {
			for (auto b : modal->findChildren<QPushButton *>()) {
				if (b->text() == text) {
					return b;
				}
			}
			abort();
		};
		auto *apply = get("确认应用");
		auto *area = modal->findChild<QScrollArea *>();
		auto *status = modal->findChild<QLabel *>("live2dStatus");
		assert(area && area->verticalScrollBar()->maximum() > 0);
		assert(status && status->isVisible() && !area->isAncestorOf(status));
		for (auto *action : {get("返回"), get("添加到当前场景"), apply}) {
			assert(action->isVisible() && !area->isAncestorOf(action));
			assert(modal->rect().contains(action->geometry()));
			assert(action->geometry().top() > area->geometry().bottom());
		}
		if (phase == 0) {
			bool scanned = false;
			for (auto l : modal->findChildren<QLabel *>()) {
				scanned |= l->text().contains("avatar.moc3");
			}
			if (!scanned) {
				return;
			}
			assert(!apply->isEnabled() && !get("添加到当前场景")->isEnabled());
			auto *size = modal->findChild<QSpinBox *>("live2dRenderSize");
			assert(size && size->value() == 1920 && size->minimum() == 256 && size->maximum() == 4096);
			assert(modal->findChild<QCheckBox *>("live2dAutoTrack")->isChecked());
			size->setValue(1567);
			get("透明测试图")->click();
			phase++;
		} else if (phase == 1 && apply->isEnabled()) {
			assert(live == 1);
			area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
			assert(!get("添加到当前场景")->isEnabled());
			apply->click();
			assert(status->text().contains("已应用") && !apply->isEnabled());
			assert(get("添加到当前场景")->isEnabled());
			get("返回")->click();
			phase++;
		} else if (phase == 2) {
			assert(modal->findChild<QSpinBox *>("live2dRenderSize")->value() == 1567);
			get("透明测试图")->click();
			phase++;
		} else if (phase == 3 && apply->isEnabled()) {
			assert(live == 2 && !get("添加到当前场景")->isEnabled());
			get("返回")->click();
			phase++;
		}
	});
	timer.start(30);
	QTimer::singleShot(5000, [] { abort(); });
	shortcut->click();
	assert(shortcut->text().contains("透明测试图"));
	assert(phase == 2 && live == 1 && row->text() == "透明测试图");
	clickSourcePicker(source);
	assert(phase == 4 && live == 1 && row->text() == "透明测试图");
	live2d::shutdown();
	assert(!live);
}
