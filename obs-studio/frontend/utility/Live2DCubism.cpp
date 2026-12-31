/* SPDX-License-Identifier: GPL-2.0-or-later */
// Optional adapter for the user's Cubism Native SDK. No SDK or model assets are vendored.
#include "Live2DCubism.hpp"
#include <obs.h>
#include <util/platform.h>
#include "Live2DTexture.hpp"
#include <CubismFramework.hpp>
#include <Id/CubismId.hpp>
#include <Model/CubismUserModel.hpp>
#include <Rendering/OpenGL/CubismRenderer_OpenGLES2.hpp>
#if __has_include(<Rendering/OpenGL/CubismOffscreenManager_OpenGLES2.hpp>)
#include <Rendering/OpenGL/CubismOffscreenManager_OpenGLES2.hpp>
#define OBS_CUBISM_OFFSCREEN_MANAGER
#endif

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace live2d {
namespace {
namespace sdk = Live2D::Cubism::Framework;
using Renderer = sdk::Rendering::CubismRenderer_OpenGLES2;

#ifdef OBS_CUBISM_OFFSCREEN_MANAGER
using OffscreenManager = sdk::Rendering::CubismOffscreenManager_OpenGLES2;

// 5-r.6 shares its render targets across models. Each OBS texture is a separate frame.
struct OffscreenFrame {
	OffscreenManager *manager = OffscreenManager::GetInstance();
	OffscreenFrame() { manager->BeginFrameProcess(); }
	~OffscreenFrame()
	{
		manager->EndFrameProcess();
		manager->ReleaseStaleRenderTextures();
	}
};
#endif

struct Allocator final : sdk::ICubismAllocator {
	void *Allocate(size_t n) override { return std::malloc(n); }
	void Deallocate(void *p) override { std::free(p); }
	void *AllocateAligned(size_t n, unsigned alignment) override
	{
		void *p = nullptr;
		return posix_memalign(&p, std::max<size_t>(alignment, sizeof(void *)), n) ? nullptr : p;
	}
	void DeallocateAligned(void *p) override { std::free(p); }
};

bool initializeFramework()
{
	if (sdk::CubismFramework::IsInitialized()) {
		return true;
	}
	static Allocator allocator;
	static sdk::CubismFramework::Option options{};
	options.LoggingLevel = sdk::CubismFramework::Option::LogLevel_Off;
	options.LoadFileFunction = [](std::string name, unsigned *size) -> unsigned char * {
		QFile f(":/cubism/" + QFileInfo(QString::fromStdString(name)).fileName());
		auto bytes = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		*size = unsigned(bytes.size());
		if (bytes.isEmpty()) {
			blog(LOG_ERROR, "[Live2D] Missing shader: %s", name.c_str());
			return nullptr;
		}
		auto data = new unsigned char[*size + 1];
		std::memcpy(data, bytes.constData(), *size + 1);
		return data;
	};
	options.ReleaseBytesFunction = [](unsigned char *data) {
		delete[] data;
	};
	if (!sdk::CubismFramework::StartUp(&allocator, &options)) {
		return false;
	}
	sdk::CubismFramework::Initialize();
	return sdk::CubismFramework::IsInitialized();
}

QByteArray readFile(const QString &path)
{
	DecodeScope outside;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly) || f.size() <= 0 || f.size() > 128 * 1024 * 1024) {
		return {};
	}
	return f.readAll();
}

const unsigned char *bytes(const QByteArray &data)
{
	return reinterpret_cast<const unsigned char *>(data.constData());
}

class Rig final : public CubismRig, public sdk::CubismUserModel {
	GLuint fbo = 0;
	int side = 0;
	QList<GLuint> textures;
	QStringList ids;
	std::array<int, std::size(channels)> mapping{};
	QList<sdk::ACubismMotion *> motions, expressions;
	sdk::ACubismMotion *idle = nullptr;
	uint64_t previous = 0;

	bool resources(const Model &m, Preview &out)
	{
		const auto refs =
			QJsonDocument::fromJson(readFile(m.manifestPath)).object()["FileReferences"].toObject();
		if (refs.isEmpty() || m.resourcePath(refs["Moc"].toString()) != m.corePath) {
			return false;
		}
		for (const auto *key : {"Physics", "Pose"}) {
			if (!refs.contains(key)) {
				continue;
			}
			auto data = readFile(m.resourcePath(refs[key].toString()));
			if (!QJsonDocument::fromJson(data).isObject()) {
				return false;
			}
			if (qstrcmp(key, "Physics") == 0) {
				LoadPhysics(bytes(data), data.size());
				if (!_physics) {
					return false;
				}
			} else {
				LoadPose(bytes(data), data.size());
				if (!_pose) {
					return false;
				}
			}
		}
		auto groups = refs["Motions"].toObject();
		for (auto it = groups.begin(); it != groups.end(); ++it) {
			for (const auto &entry : it.value().toArray()) {
				auto data = readFile(m.resourcePath(entry.toObject()["File"].toString()));
				if (!QJsonDocument::fromJson(data).isObject()) {
					return false;
				}
				auto motion = LoadMotion(bytes(data), data.size(), "", nullptr, nullptr, nullptr,
							 nullptr, -1, true);
				if (!motion) {
					return false;
				}
				motions << motion;
				if (!idle && !it.key().compare("Idle", Qt::CaseInsensitive)) {
					idle = motion;
				}
			}
		}
		for (const auto &entry : refs["Expressions"].toArray()) {
			auto obj = entry.toObject();
			auto data = readFile(m.resourcePath(obj["File"].toString()));
			if (!QJsonDocument::fromJson(data).isObject()) {
				return false;
			}
			auto exp = LoadExpression(bytes(data), data.size(), "");
			if (!exp) {
				return false;
			}
			expressions << exp;
			out.expressions << obj["Name"].toString(obj["File"].toString());
		}
		return true;
	}

public:
	~Rig() override
	{
		_motionManager->StopAllMotions();
		_expressionManager->StopAllMotions();
		for (auto motion : motions) {
			sdk::ACubismMotion::Delete(motion);
		}
		for (auto exp : expressions) {
			sdk::ACubismMotion::Delete(exp);
		}
		DeleteRenderer();
		if (fbo) {
			glDeleteFramebuffers(1, &fbo);
		}
		glDeleteTextures(textures.size(), textures.constData());
	}

	QString load(const Model &m, gs_texture_t *target, Preview &out)
	{
		auto core = readFile(m.corePath);
		if (!core.startsWith("MOC3")) {
			return QStringLiteral("读取模型核心失败");
		}
		LoadModel(bytes(core), core.size(), true);
		if (!_model || !_modelMatrix) {
			return QStringLiteral("Cubism 无法加载核心，请检查版本或完整性");
		}
		core.clear();
		for (int i = 0; i < _model->GetDrawableCount(); ++i) {
			int index = _model->GetDrawableTextureIndex(i);
			if (index < 0 || index >= m.textures.size()) {
				return QStringLiteral("模型引用的贴图索引 %1 不在清单中").arg(index);
			}
		}
		for (int i = 0; i < _model->GetParameterCount(); ++i) {
			ids << QString::fromUtf8(_model->GetParameterId(i)->GetString().GetRawString());
		}
		out.parameters = ids;
		if (!resources(m, out)) {
			return QStringLiteral("动作、物理、姿势、表情或清单加载失败");
		}
		configure({}, 0);
		if (_model->GetCanvasWidth() > _model->GetCanvasHeight()) {
			_modelMatrix->SetWidth(2);
		} else {
			_modelMatrix->SetHeight(2);
		}
		{
			GLState restore;
			side = int(gs_texture_get_width(target));
			if (side != int(gs_texture_get_height(target)) || side < minRenderSize || side > maxRenderSize)
				return QStringLiteral("人物渲染目标尺寸无效");
			GLint minor = 0;
			glGetIntegerv(GL_MINOR_VERSION, &minor);
			if (minor < 1)
				return QStringLiteral("核验纹理需要 OpenGL ES 3.1");
			GLint limit = 0, viewport[2] = {};
			glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
			glGetIntegerv(GL_MAX_VIEWPORT_DIMS, viewport);
			if (side > std::min({limit, viewport[0], viewport[1]}))
				return QStringLiteral("GPU 不支持 %1 × %1 渲染，请降低边长").arg(side);
#ifdef OBS_CUBISM_OFFSCREEN_MANAGER
			CreateRenderer(side, side);
#else
			CreateRenderer();
#endif
			auto renderer = GetRenderer<Renderer>();
			if (!renderer) {
				return QStringLiteral("Cubism GLES 初始化失败");
			}
			// The default 256 px mask atlas blurs clipped details at HD sizes.
			// Allocate only for mask types actually used by this model.
#ifdef OBS_CUBISM_OFFSCREEN_MANAGER
			if (_model->IsUsingMasking())
				renderer->SetDrawableClippingMaskBufferSize(side, side);
			if (_model->IsUsingMaskingForOffscreen())
				renderer->SetOffscreenClippingMaskBufferSize(side, side);
#else
			if (_model->IsUsingMasking())
				renderer->SetClippingMaskBufferSize(side, side);
#endif
			renderer->IsPremultipliedAlpha(true);
			renderer->SetMvpMatrix(_modelMatrix);
			auto handle = static_cast<GLuint *>(gs_texture_get_obj(target));
			if (!handle || !*handle) {
				return QStringLiteral("需要 OBS OpenGL ES 后端");
			}
			glBindTexture(GL_TEXTURE_2D, *handle);
			GLint width = 0, height = 0;
			glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
			glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
			if (width != side || height != side)
				return QStringLiteral("人物纹理实际尺寸 %1 × %2 与渲染边长 %3 不符")
					.arg(width).arg(height).arg(side);
			blog(LOG_INFO, "[Live2D] GLES target=%dx%d", width, height);
			glGenFramebuffers(1, &fbo);
			glBindFramebuffer(GL_FRAMEBUFFER, fbo);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *handle, 0);
			if (!fbo || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
				return QStringLiteral("人物离屏纹理不可用");
			}
		}
		for (int i = 0; i < m.textures.size(); ++i) {
			const auto &t = m.textures[i];
			auto reason = uploadTexture(t, textures);
			if (!reason.isEmpty()) {
				return QStringLiteral("[%1] %2 (%3 × %4) %5")
					.arg(i)
					.arg(t.path)
					.arg(t.width)
					.arg(t.height)
					.arg(reason);
			}
			GetRenderer<Renderer>()->BindTexture(i, textures.last());
			blog(LOG_INFO, "[Live2D] slot=%d uploaded=%dx%d", i, t.width, t.height);
		}
		if (!draw(nullptr, &out.image)) {
			return QStringLiteral("首帧为空或渲染失败，请检查模型、着色器和 GPU 内存");
		}
		return {};
	}

	void configure(const QStringList &bindings, int expression) override
	{
		for (size_t i = 0; i < mapping.size(); ++i) {
			const auto id = parameterBinding(ids, bindings, int(i));
			mapping[i] = id.isEmpty() ? -1 : ids.indexOf(id);
		}
		_expressionManager->StopAllMotions();
		if (expression > 0 && expression <= expressions.size()) {
			_expressionManager->StartMotion(expressions[expression - 1], false);
		}
	}

	bool draw(const Signals *values, QImage *first) override
	{
		GLState restore;
		const auto now = os_gettime_ns();
		float dt = previous ? std::min(.1f, float(now - previous) * 1e-9f) : 1.f / 30;
		previous = now;
		_model->LoadParameters();
		if (idle && _motionManager->IsFinished()) {
			_motionManager->StartMotionPriority(idle, false, 1);
		}
		_motionManager->UpdateMotion(_model, dt);
		_model->SaveParameters();
		const float blink = std::max(0.f, 1.f - std::abs(float(now % 4300000000ULL) * 1e-9f - 2.f) * 10.f);
		for (size_t i = 0; i < mapping.size(); ++i) {
			int k = mapping[i];
			if (k < 0) {
				continue;
			}
			const bool eye = i == 3 || i == 4;
			if (!values && !(eye && blink > 0)) {
				continue;
			}
			auto lo = _model->GetParameterMinimumValue(k);
			auto hi = _model->GetParameterMaximumValue(k);
			auto neutral = _model->GetParameterDefaultValue(k);
			float x = values ? (*values)[i] : 1 - blink;
			float target = eye ? lo + x * (std::clamp(1.f, lo, hi) - lo)
					   : neutral + x * (x < 0 ? neutral - lo : hi - neutral);
			_model->SetParameterValue(k, std::clamp(target, lo, hi));
		}
		_expressionManager->UpdateMotion(_model, dt);
		if (_physics) {
			_physics->Evaluate(_model, dt);
		}
		if (_pose) {
			_pose->UpdateParameters(_model, dt);
		}
		_model->Update();
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glViewport(0, 0, side, side);
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
#ifdef OBS_CUBISM_OFFSCREEN_MANAGER
		OffscreenFrame frame;
#endif
		GetRenderer<Renderer>()->DrawModel();
		if (!first) {
			return glGetError() == GL_NO_ERROR;
		}
		// One thumbnail readback per candidate. OBS samples the same texture directly thereafter.
		QImage raw(side, side, QImage::Format_RGBA8888_Premultiplied);
		if (raw.isNull()) {
			return false;
		}
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
		glReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, raw.bits());
		if (glGetError() != GL_NO_ERROR) {
			return false;
		}
		for (qsizetype i = 3; i < raw.sizeInBytes(); i += 4) {
			if (raw.constBits()[i]) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
				*first = std::move(raw).flipped(Qt::Vertical);
#else
				*first = raw.mirrored();
#endif
				return !first->isNull();
			}
		}
		return false;
	}
};
} // namespace

std::unique_ptr<CubismRig> loadCubism(const Model &model, gs_texture_t *target, Preview &preview)
{
	try {
		if (!initializeFramework()) {
			preview.error = QStringLiteral("Cubism 初始化失败");
			return {};
		}
		auto rig = std::make_unique<Rig>();
		preview.error = rig->load(model, target, preview);
		if (preview.error.isEmpty()) {
			return rig;
		}
	} catch (const std::bad_alloc &) {
		preview.error = QStringLiteral("内存不足，已取消模型切换");
	}
	return {};
}

void shutdownCubism()
{
	if (sdk::CubismFramework::IsInitialized()) {
#ifdef OBS_CUBISM_OFFSCREEN_MANAGER
		OffscreenManager::ReleaseInstance();
#endif
		sdk::CubismFramework::Dispose();
		sdk::CubismFramework::CleanUp();
	}
}
} // namespace live2d
