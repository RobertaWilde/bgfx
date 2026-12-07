/*
 * Copyright 2018 Eric Arnebäck. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

/*
 * Reference(s):
 * - Next Generation Post Processing in Call of Duty: Advanced Warfare
 *   https://web.archive.org/web/20180920045230/http://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare
 */

#include <bgfx/bloom.h>

#include "common.h"
#include "bgfx_utils.h"
#include "imgui/imgui.h"
#include "camera.h"

namespace
{

constexpr uint16_t kMaxLevels = bgfx::bloom::kMaxLevels;

constexpr uint16_t kViewGeometry   = 0;
constexpr uint16_t kViewBright     = 1;
constexpr uint16_t kViewDownsample = kViewBright + 1;
constexpr uint16_t kViewWeight     = kViewDownsample + kMaxLevels - 1;
constexpr uint16_t kViewUpsample   = kViewWeight + kMaxLevels;
constexpr uint16_t kViewCombine    = kViewUpsample + kMaxLevels - 1;

struct PosVertex
{
	float m_x;
	float m_y;
	float m_z;

	static void init()
	{
		ms_layout
			.begin()
			.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
			.end();
	}

	static bgfx::VertexLayout ms_layout;
};

bgfx::VertexLayout PosVertex::ms_layout;

struct PosTexCoord0Vertex
{
	float m_x;
	float m_y;
	float m_z;
	float m_u;
	float m_v;

	static void init()
	{
		ms_layout
			.begin()
			.add(bgfx::Attrib::Position,  3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
			.end();
	}

	static bgfx::VertexLayout ms_layout;
};

bgfx::VertexLayout PosTexCoord0Vertex::ms_layout;

constexpr float cs = 0.29f;

static PosVertex s_cubeVertices[24] =
{
	{-cs,  cs,  cs },
	{ cs,  cs,  cs },
	{-cs, -cs,  cs },
	{ cs, -cs,  cs },
	{-cs,  cs, -cs },
	{ cs,  cs, -cs },
	{-cs, -cs, -cs },
	{ cs, -cs, -cs },
	{-cs,  cs,  cs },
	{ cs,  cs,  cs },
	{-cs,  cs, -cs },
	{ cs,  cs, -cs },
	{-cs, -cs,  cs },
	{ cs, -cs,  cs },
	{-cs, -cs, -cs },
	{ cs, -cs, -cs },
	{ cs, -cs,  cs },
	{ cs,  cs,  cs },
	{ cs, -cs, -cs },
	{ cs,  cs, -cs },
	{-cs, -cs,  cs },
	{-cs,  cs,  cs },
	{-cs, -cs, -cs },
	{-cs,  cs, -cs },
};

static const uint16_t s_cubeIndices[36] =
{
	 0,  2,  1,
	 1,  2,  3,
	 4,  5,  6,
	 5,  7,  6,

	 8, 10,  9,
	 9, 10, 11,
	12, 13, 14,
	13, 15, 14,

	16, 18, 17,
	17, 18, 19,
	20, 21, 22,
	21, 23, 22,
};

void screenSpaceQuad(bool _originBottomLeft, float _width = 1.0f, float _height = 1.0f)
{
	if (3 == bgfx::getAvailTransientVertexBuffer(3, PosTexCoord0Vertex::ms_layout) )
	{
		bgfx::TransientVertexBuffer vb;
		bgfx::allocTransientVertexBuffer(&vb, 3, PosTexCoord0Vertex::ms_layout);
		PosTexCoord0Vertex* vertex = (PosTexCoord0Vertex*)vb.data;

		const float minx = -_width;
		const float maxx =  _width;
		const float miny = 0.0f;
		const float maxy = _height*2.0f;

		const float minu = -1.0f;
		const float maxu =  1.0f;

		const float zz = 0.0f;

		float minv = 0.0f;
		float maxv = 2.0f;

		if (_originBottomLeft)
		{
			float temp = minv;
			minv = maxv;
			maxv = temp;

			minv -= 1.0f;
			maxv -= 1.0f;
		}

		vertex[0].m_x = minx;
		vertex[0].m_y = miny;
		vertex[0].m_z = zz;
		vertex[0].m_u = minu;
		vertex[0].m_v = minv;

		vertex[1].m_x = maxx;
		vertex[1].m_y = miny;
		vertex[1].m_z = zz;
		vertex[1].m_u = maxu;
		vertex[1].m_v = minv;

		vertex[2].m_x = maxx;
		vertex[2].m_y = maxy;
		vertex[2].m_z = zz;
		vertex[2].m_u = maxu;
		vertex[2].m_v = maxv;

		bgfx::setVertexBuffer(0, &vb);
	}
}

bool isBloomView(bgfx::ViewId _view)
{
	return _view >= kViewBright
		&& _view <= kViewCombine
		;
}

class ExampleBloom : public entry::AppI
{
public:
	ExampleBloom(const char* _name, const char* _description, const char* _url)
		: entry::AppI(_name, _description, _url)
	{
	}

	void init(int32_t _argc, const char* const* _argv, uint32_t _width, uint32_t _height) override
	{
		Args args(_argc, _argv);

		m_width  = _width;
		m_height = _height;
		m_debug  = BGFX_DEBUG_TEXT | BGFX_DEBUG_PROFILER;
		m_reset  = BGFX_RESET_VSYNC;

		bgfx::Init init;
		init.type     = args.m_type;
		init.vendorId = args.m_pciId;
		init.swapChain.nwh     = entry::getNativeWindowHandle(entry::kDefaultWindowHandle);
		init.swapChain.ndt     = entry::getNativeDisplayHandle();
		init.platformData.type = entry::getNativeWindowHandleType();
		init.swapChain.width   = m_width;
		init.swapChain.height  = m_height;
		init.reset  = m_reset;
		bgfx::init(init);

		bgfx::setDebug(m_debug);

		bgfx::setPaletteColor(0, UINT32_C(0x00000000) );

		bgfx::setViewClear(kViewGeometry
			, BGFX_CLEAR_COLOR|BGFX_CLEAR_DEPTH
			, 1.0f
			, 0
			, 0
			, 0
			);

		PosVertex::init();
		PosTexCoord0Vertex::init();

		m_vbh = bgfx::createVertexBuffer(
			  bgfx::makeRef(s_cubeVertices, sizeof(s_cubeVertices) )
			, PosVertex::ms_layout
			);

		m_ibh = bgfx::createIndexBuffer(bgfx::makeRef(s_cubeIndices, sizeof(s_cubeIndices) ) );

		s_albedo      = bgfx::createUniform("s_albedo",      bgfx::UniformType::Sampler);
		s_tex         = bgfx::createUniform("s_tex",         bgfx::UniformType::Sampler);
		s_light       = bgfx::createUniform("s_light",       bgfx::UniformType::Sampler);
		u_pixelSize   = bgfx::createUniform("u_pixelSize",   bgfx::UniformType::Vec4);
		u_intensity   = bgfx::createUniform("u_intensity",   bgfx::UniformType::Vec4);
		u_bloomParams = bgfx::createUniform("u_bloomParams", bgfx::UniformType::Vec4);
		u_weight      = bgfx::createUniform("u_weight",      bgfx::UniformType::Vec4);
		u_color       = bgfx::createUniform("u_color",       bgfx::UniformType::Vec4);
		u_mtx         = bgfx::createUniform("u_mtx",         bgfx::UniformType::Mat4);

		m_geomProgram       = loadProgram("vs_albedo_output", "fs_albedo_output");
		m_brightProgram     = loadProgram("vs_fullscreen",    "fs_bloom_bright");
		m_downsampleProgram = loadProgram("vs_fullscreen",    "fs_downsample");
		m_weightProgram     = loadProgram("vs_fullscreen",    "fs_bloom_weight");
		m_upsampleProgram   = loadProgram("vs_fullscreen",    "fs_upsample");
		m_combineProgram    = loadProgram("vs_fullscreen",    "fs_bloom_combine");

		m_gbuffer = BGFX_INVALID_HANDLE;

		for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
		{
			m_rawFb[ii]      = BGFX_INVALID_HANDLE;
			m_weightedFb[ii] = BGFX_INVALID_HANDLE;
		}

		imguiCreate();

		m_caps = bgfx::getCaps();

		m_oldWidth      = 0;
		m_oldHeight     = 0;
		m_oldLevelCount = 0;
		m_oldReset      = m_reset;

		m_scrollArea = 0;

		cameraCreate();
		cameraSetPosition({ 0.0f, 0.0f, -15.0f });
		cameraSetVerticalAngle(0.0f);

		m_frameTime.reset();
	}

	virtual int shutdown() override
	{
		cameraDestroy();
		imguiDestroy();

		destroyTextures();

		for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
		{
			if (bgfx::isValid(m_rawFb[ii]) )
			{
				bgfx::destroy(m_rawFb[ii]);
			}

			if (bgfx::isValid(m_weightedFb[ii]) )
			{
				bgfx::destroy(m_weightedFb[ii]);
			}
		}

		bgfx::destroy(m_ibh);
		bgfx::destroy(m_vbh);

		bgfx::destroy(m_geomProgram);
		bgfx::destroy(m_brightProgram);
		bgfx::destroy(m_downsampleProgram);
		bgfx::destroy(m_weightProgram);
		bgfx::destroy(m_upsampleProgram);
		bgfx::destroy(m_combineProgram);

		bgfx::destroy(s_albedo);
		bgfx::destroy(s_tex);
		bgfx::destroy(s_light);

		bgfx::destroy(u_mtx);
		bgfx::destroy(u_pixelSize);
		bgfx::destroy(u_intensity);
		bgfx::destroy(u_bloomParams);
		bgfx::destroy(u_weight);
		bgfx::destroy(u_color);

		bgfx::shutdown();

		return 0;
	}

	void destroyTextures()
	{
		if (bgfx::isValid(m_gbuffer) )
		{
			bgfx::destroy(m_gbuffer);
			m_gbuffer = BGFX_INVALID_HANDLE;
		}

		if (bgfx::isValid(m_albedoTexture) )
		{
			bgfx::destroy(m_albedoTexture);
			m_albedoTexture = BGFX_INVALID_HANDLE;
		}

		if (bgfx::isValid(m_sourceTexture) )
		{
			bgfx::destroy(m_sourceTexture);
			m_sourceTexture = BGFX_INVALID_HANDLE;
		}

		if (bgfx::isValid(m_depthTexture) )
		{
			bgfx::destroy(m_depthTexture);
			m_depthTexture = BGFX_INVALID_HANDLE;
		}
	}

	void createTargets(const bgfx::bloom::Plan& _plan)
	{
		const uint64_t tsFlags = 0
			| BGFX_TEXTURE_RT
			| BGFX_SAMPLER_U_CLAMP
			| BGFX_SAMPLER_V_CLAMP
			;

		m_albedoTexture = bgfx::createTexture2D(
			  uint16_t(m_width)
			, uint16_t(m_height)
			, false
			, 1
			, bgfx::TextureFormat::RGBA16F
			, tsFlags
			);

		m_sourceTexture = bgfx::createTexture2D(
			  uint16_t(m_width)
			, uint16_t(m_height)
			, false
			, 1
			, bgfx::TextureFormat::RGBA16F
			, tsFlags
			);

		m_depthTexture = bgfx::createTexture2D(
			  uint16_t(m_width)
			, uint16_t(m_height)
			, false
			, 1
			, bgfx::TextureFormat::D32F
			, tsFlags
			);

		bgfx::TextureHandle gbufferTex[] =
		{
			m_albedoTexture,
			m_sourceTexture,
			m_depthTexture,
		};

		m_gbuffer = bgfx::createFrameBuffer(BX_COUNTOF(gbufferTex), gbufferTex, false);

		for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
		{
			if (bgfx::isValid(m_rawFb[ii]) )
			{
				bgfx::destroy(m_rawFb[ii]);
				m_rawFb[ii] = BGFX_INVALID_HANDLE;
			}

			if (bgfx::isValid(m_weightedFb[ii]) )
			{
				bgfx::destroy(m_weightedFb[ii]);
				m_weightedFb[ii] = BGFX_INVALID_HANDLE;
			}
		}

		for (uint32_t ii = 0; ii < _plan.levelCount; ++ii)
		{
			const bgfx::bloom::Level& level = _plan.levels[ii];
			m_rawFb[ii] = bgfx::createFrameBuffer(
				  uint16_t(level.width)
				, uint16_t(level.height)
				, bgfx::TextureFormat::RGBA16F
				, tsFlags
				);
			m_weightedFb[ii] = bgfx::createFrameBuffer(
				  uint16_t(level.width)
				, uint16_t(level.height)
				, bgfx::TextureFormat::RGBA16F
				, tsFlags
				);
		}
	}

	float bloomGpuTimeMs(const bgfx::Stats* _stats) const
	{
		if (NULL == _stats
		||  0 >= _stats->gpuTimerFreq
		||  NULL == _stats->viewStats)
		{
			return 0.0f;
		}

		const double toMs = 1000.0 / double(_stats->gpuTimerFreq);
		double bloomMs = 0.0;

		for (uint16_t ii = 0; ii < _stats->numViewStats; ++ii)
		{
			const bgfx::ViewStats& viewStats = _stats->viewStats[ii];
			if (isBloomView(viewStats.view)
			&&  bgfx::ViewStatsType::Draw == viewStats.type)
			{
				bloomMs += double(viewStats.gpuTimeEnd - viewStats.gpuTimeBegin) * toMs;
			}
		}

		return float(bloomMs);
	}

	void drawSettings(const bgfx::bloom::ValidationReport& _validation)
	{
		ImGui::SetNextWindowPos(
			  ImVec2(m_width - m_width / 3.0f - 10.0f, 10.0f)
			, ImGuiCond_FirstUseEver
			);
		ImGui::SetNextWindowSize(
			  ImVec2(m_width / 3.0f, m_height * 0.76f)
			, ImGuiCond_FirstUseEver
			);
		ImGui::Begin("Bloom settings", NULL, 0);

		ImGui::SliderFloat("Threshold", &m_bloomSettings.threshold, 0.0f, 4.0f, "%.2f");
		ImGui::SliderFloat("Soft knee", &m_bloomSettings.softKnee, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("Intensity", &m_bloomSettings.intensity, 0.0f, 4.0f, "%.2f");
		int levelCount = int(m_bloomSettings.levelCount);
		if (ImGui::SliderInt("Levels", &levelCount, 1, int(kMaxLevels) ) )
		{
			m_bloomSettings.levelCount = uint32_t(levelCount);
		}

		if (ImGui::Button("Zero weights") )
		{
			for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
			{
				m_bloomSettings.weights[ii] = 0.0f;
			}
		}

		ImGui::SameLine();
		if (ImGui::Button("Reset weights") )
		{
			const bgfx::bloom::Settings defaults;
			for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
			{
				m_bloomSettings.weights[ii] = defaults.weights[ii];
			}
		}

		for (uint32_t ii = 0; ii < m_bloomPlan.levelCount; ++ii)
		{
			ImGui::PushID(int(ii) );
			char label[32];
			bx::snprintf(label, sizeof(label), "Weight %u", ii);
			ImGui::SliderFloat(label, &m_bloomSettings.weights[ii], 0.0f, 1.0f, "%.2f");
			ImGui::PopID();
		}

		ImGui::Separator();
		ImGui::Text("Level -> resolution -> weight -> energy");

		const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders
			| ImGuiTableFlags_RowBg
			| ImGuiTableFlags_SizingStretchProp
			;

		if (ImGui::BeginTable("BloomLevels", 5, tableFlags) )
		{
			ImGui::TableSetupColumn("Level");
			ImGui::TableSetupColumn("Resolution");
			ImGui::TableSetupColumn("Weight");
			ImGui::TableSetupColumn("Normalized");
			ImGui::TableSetupColumn("Energy");
			ImGui::TableHeadersRow();

			for (uint32_t ii = 0; ii < m_bloomPlan.levelCount; ++ii)
			{
				const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::Text("%u", ii);
				ImGui::TableNextColumn();
				ImGui::Text("%ux%u", level.width, level.height);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", double(level.weight) );
				ImGui::TableNextColumn();
				ImGui::Text("%.4f", double(level.normalizedWeight) );
				ImGui::TableNextColumn();
				ImGui::Text("%.4f", level.energyContribution);
			}

			ImGui::EndTable();
		}

		const ImVec4 okColor(0.55f, 1.0f, 0.55f, 1.0f);
		const ImVec4 badColor(1.0f, 0.45f, 0.45f, 1.0f);

		if (_validation.ok() )
		{
			ImGui::TextColored(okColor
				, "Normalized sum: %.6f, energy sum: %.6f"
				, _validation.normalizedWeightSum
				, _validation.energyContributionSum
				);
		}
		else
		{
			ImGui::TextColored(badColor, "Plan invalid: %s"
				, bgfx::bloom::statusName(_validation.status)
				);
		}

		if (!m_bloomPlan.hasWeights)
		{
			ImGui::TextColored(okColor, "All weights are zero: bloom is a valid no-op.");
		}

		ImGui::Separator();

		const float bloomMs = bloomGpuTimeMs(bgfx::getStats() );
		m_bloomGpuMsMax = bx::max(m_bloomGpuMsMax, bloomMs);
		ImGui::Text("Bloom GPU: %.3f ms", bloomMs);
		ImGui::Text("Bloom GPU max: %.3f ms", m_bloomGpuMsMax);

		if (m_width >= 3840
		&&  m_height >= 2160)
		{
			const bool withinBudget = bloomMs <= bgfx::bloom::kFrameBudgetMs;
			ImGui::TextColored(
				  withinBudget ? okColor : badColor
				, "4K gate: %.3f / %.3f ms"
				, bloomMs
				, bgfx::bloom::kFrameBudgetMs
				);
		}
		else
		{
			ImGui::Text("4K gate is measured when the backbuffer is at least 3840x2160.");
		}

		ImGui::End();
	}

	void setBloomView(
		  bgfx::ViewId _view
		, const char* _name
		, uint16_t _width
		, uint16_t _height
		, bgfx::FrameBufferHandle _fb
		, const float _proj[16]
		)
	{
		bgfx::setViewName(_view, _name);
		bgfx::setViewRect(_view, 0, 0, _width, _height);
		bgfx::setViewFrameBuffer(_view, _fb);
		bgfx::setViewTransform(_view, NULL, _proj);
	}

	bool update() override
	{
		if (!entry::processEvents(m_width, m_height, m_debug, m_reset, &m_mouseState) )
		{
			m_frameTime.frame();
			const float time      = bx::toSeconds<float>(m_frameTime.getDurationTime() );
			const float deltaTime = bx::toSeconds<float>(m_frameTime.getDeltaTime() );

			imguiBeginFrame(
				  m_mouseState.m_mx
				, m_mouseState.m_my
				, (m_mouseState.m_buttons[entry::MouseButton::Left  ] ? IMGUI_MBUT_LEFT   : 0)
				| (m_mouseState.m_buttons[entry::MouseButton::Right ] ? IMGUI_MBUT_RIGHT  : 0)
				| (m_mouseState.m_buttons[entry::MouseButton::Middle] ? IMGUI_MBUT_MIDDLE : 0)
				, m_mouseState.m_mz
				, uint16_t(m_width)
				, uint16_t(m_height)
				);

			showExampleDialog(this);

			if (2 > m_caps->limits.maxFBAttachments)
			{
				bool blink = uint32_t(time*3.0f)&1;
				bgfx::dbgTextPrintf(0, 0, blink ? 0x4f : 0x04, " MRT not supported by GPU. ");

				bgfx::setViewRect(kViewGeometry, 0, 0, uint16_t(m_width), uint16_t(m_height) );
				bgfx::touch(kViewGeometry);
			}
			else
			{
				const bgfx::bloom::PlanResult planResult = bgfx::bloom::createPlan(
					  m_bloomSettings
					, m_width
					, m_height
					);

				if (planResult.ok() )
				{
					m_bloomPlan = planResult.plan;
				}

				const bgfx::bloom::ValidationReport validation =
					bgfx::bloom::validatePlan(m_bloomPlan);

				if (m_oldWidth      != m_width
				||  m_oldHeight     != m_height
				||  m_oldLevelCount != m_bloomPlan.levelCount
				||  m_oldReset      != m_reset
				||  !bgfx::isValid(m_gbuffer) )
				{
					m_oldWidth      = m_width;
					m_oldHeight     = m_height;
					m_oldLevelCount = m_bloomPlan.levelCount;
					m_oldReset      = m_reset;

					destroyTextures();
					createTargets(m_bloomPlan);
				}

				drawSettings(validation);

				cameraUpdate(deltaTime, m_mouseState, ImGui::MouseOverArea() );

				float view[16];
				cameraGetViewMtx(view);

				float proj[16];
				bx::mtxProj(proj, 60.0f, float(m_width) / float(m_height), 0.1f, 100.0f, m_caps->homogeneousDepth);

				bgfx::setViewName(kViewGeometry, "Geometry");
				bgfx::setViewRect(kViewGeometry, 0, 0, uint16_t(m_width), uint16_t(m_height) );
				bgfx::setViewFrameBuffer(kViewGeometry, m_gbuffer);
				bgfx::setViewTransform(kViewGeometry, view, proj);

				bx::mtxOrtho(proj, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 100.0f, 0.0f, m_caps->homogeneousDepth);

				const bgfx::bloom::Level& level0 = m_bloomPlan.levels[0];
				setBloomView(
					  kViewBright
					, "Bloom bright extract"
					, uint16_t(level0.width)
					, uint16_t(level0.height)
					, m_rawFb[0]
					, proj
					);

				for (uint32_t ii = 1; ii < m_bloomPlan.levelCount; ++ii)
				{
					const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
					setBloomView(
						  bgfx::ViewId(kViewDownsample + ii - 1)
						, "Bloom downsample"
						, uint16_t(level.width)
						, uint16_t(level.height)
						, m_rawFb[ii]
						, proj
						);
				}

				for (uint32_t ii = 0; ii < m_bloomPlan.levelCount; ++ii)
				{
					const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
					setBloomView(
						  bgfx::ViewId(kViewWeight + ii)
						, "Bloom weight"
						, uint16_t(level.width)
						, uint16_t(level.height)
						, m_weightedFb[ii]
						, proj
						);
				}

				for (uint32_t ii = 0; ii + 1 < m_bloomPlan.levelCount; ++ii)
				{
					const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
					setBloomView(
						  bgfx::ViewId(kViewUpsample + ii)
						, "Bloom weighted upsample"
						, uint16_t(level.width)
						, uint16_t(level.height)
						, m_weightedFb[ii]
						, proj
						);
				}

				bgfx::setViewName(kViewCombine, "Bloom combine");
				bgfx::setViewRect(kViewCombine, 0, 0, uint16_t(m_width), uint16_t(m_height));
				bgfx::setViewTransform(kViewCombine, NULL, proj);

				const uint32_t kNum = 9;
				const int kNumColors = 5;
				const float color[4*kNumColors] =
				{
					0.847f*3.0f, 0.365f*3.0f, 0.408f*3.0f, 1.0f,
					0.976f*3.0f, 0.827f*3.0f, 0.533f*3.0f, 1.0f,
					0.533f*3.0f, 0.867f*3.0f, 0.741f*3.0f, 1.0f,
					0.894f*3.0f, 0.620f*3.0f, 0.416f*3.0f, 1.0f,
					0.584f*3.0f, 0.788f*3.0f, 0.882f*3.0f, 1.0f,
				};

				for (uint32_t xx = 0; xx < kNum; ++xx)
				{
					bgfx::setUniform(u_color, &color[4 * (xx % kNumColors)]);

					float mtx[16];
					bx::mtxIdentity(mtx);

					const float tt = (float)xx / (float)kNum + 0.07f * time;
					const float rr = bx::sin(0.47f * time * bx::kPi2) + 1.4f;

					mtx[12] = bx::sin(tt * bx::kPi2)*rr;
					mtx[13] = bx::cos(tt * bx::kPi2)*rr;
					mtx[14] = 0.2f * (float)xx / (float)kNum;

					bgfx::setTransform(mtx);
					bgfx::setVertexBuffer(0, m_vbh);
					bgfx::setIndexBuffer(m_ibh);

					bgfx::setState(0
						| BGFX_STATE_WRITE_RGB
						| BGFX_STATE_WRITE_A
						| BGFX_STATE_WRITE_Z
						| BGFX_STATE_DEPTH_TEST_LESS
						| BGFX_STATE_MSAA
						);

					bgfx::submit(kViewGeometry, m_geomProgram);
				}

				{
					const float pixelSize[4] =
					{
						1.0f / float(level0.width),
						1.0f / float(level0.height),
						0.0f,
						0.0f,
					};
					const float params[4] =
					{
						m_bloomSettings.threshold,
						m_bloomSettings.softKnee,
						0.0f,
						0.0f,
					};

					bgfx::setUniform(u_pixelSize, pixelSize);
					bgfx::setUniform(u_bloomParams, params);
					bgfx::setTexture(0, s_tex, bgfx::getTexture(m_gbuffer, 1) );
					bgfx::setState(0
						| BGFX_STATE_WRITE_RGB
						| BGFX_STATE_WRITE_A
						);
					screenSpaceQuad(m_caps->originBottomLeft);
					bgfx::submit(kViewBright, m_brightProgram);
				}

				for (uint32_t ii = 1; ii < m_bloomPlan.levelCount; ++ii)
				{
					const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
					const float pixelSize[4] =
					{
						1.0f / float(level.width),
						1.0f / float(level.height),
						0.0f,
						0.0f,
					};

					bgfx::setUniform(u_pixelSize, pixelSize);
					bgfx::setTexture(0, s_tex, bgfx::getTexture(m_rawFb[ii-1]) );
					bgfx::setState(0
						| BGFX_STATE_WRITE_RGB
						| BGFX_STATE_WRITE_A
						);
					screenSpaceQuad(m_caps->originBottomLeft);
					bgfx::submit(bgfx::ViewId(kViewDownsample + ii - 1), m_downsampleProgram);
				}

				for (uint32_t ii = 0; ii < m_bloomPlan.levelCount; ++ii)
				{
					const float weight[4] =
					{
						float(double(m_bloomPlan.levels[ii].normalizedWeight) * double(m_bloomSettings.intensity) ),
						0.0f,
						0.0f,
						0.0f,
					};

					bgfx::setUniform(u_weight, weight);
					bgfx::setTexture(0, s_tex, bgfx::getTexture(m_rawFb[ii]) );
					bgfx::setState(0
						| BGFX_STATE_WRITE_RGB
						| BGFX_STATE_WRITE_A
						);
					screenSpaceQuad(m_caps->originBottomLeft);
					bgfx::submit(bgfx::ViewId(kViewWeight + ii), m_weightProgram);
				}

				for (uint32_t ii = 0; ii + 1 < m_bloomPlan.levelCount; ++ii)
				{
					const bgfx::bloom::Level& level = m_bloomPlan.levels[ii];
					const float pixelSize[4] =
					{
						1.0f / float(level.width),
						1.0f / float(level.height),
						0.0f,
						0.0f,
					};
					const float intensity[4] = { 1.0f, 0.0f, 0.0f, 0.0f };

					bgfx::setUniform(u_pixelSize, pixelSize);
					bgfx::setUniform(u_intensity, intensity);
					bgfx::setTexture(0, s_tex, bgfx::getTexture(m_weightedFb[ii+1]) );
					bgfx::setState(0
						| BGFX_STATE_WRITE_RGB
						| BGFX_STATE_WRITE_A
						| BGFX_STATE_BLEND_ADD
						);
					screenSpaceQuad(m_caps->originBottomLeft);
					bgfx::submit(bgfx::ViewId(kViewUpsample + ii), m_upsampleProgram);
				}

				bgfx::setTexture(0, s_albedo, bgfx::getTexture(m_gbuffer, 0) );
				bgfx::setTexture(1, s_light,  bgfx::getTexture(m_weightedFb[0]) );
				bgfx::setState(0
					| BGFX_STATE_WRITE_RGB
					| BGFX_STATE_WRITE_A
					);
				screenSpaceQuad(m_caps->originBottomLeft);
				bgfx::submit(kViewCombine, m_combineProgram);
			}

			imguiEndFrame();
			bgfx::frame();

			return true;
		}

		return false;
	}

	bgfx::VertexBufferHandle m_vbh;
	bgfx::IndexBufferHandle m_ibh;

	bgfx::UniformHandle s_albedo;
	bgfx::UniformHandle s_tex;
	bgfx::UniformHandle s_light;
	bgfx::UniformHandle u_pixelSize;
	bgfx::UniformHandle u_intensity;
	bgfx::UniformHandle u_bloomParams;
	bgfx::UniformHandle u_weight;
	bgfx::UniformHandle u_color;
	bgfx::UniformHandle u_mtx;

	bgfx::ProgramHandle m_geomProgram;
	bgfx::ProgramHandle m_brightProgram;
	bgfx::ProgramHandle m_downsampleProgram;
	bgfx::ProgramHandle m_weightProgram;
	bgfx::ProgramHandle m_upsampleProgram;
	bgfx::ProgramHandle m_combineProgram;

	bgfx::FrameBufferHandle m_gbuffer;
	bgfx::TextureHandle m_albedoTexture = BGFX_INVALID_HANDLE;
	bgfx::TextureHandle m_sourceTexture = BGFX_INVALID_HANDLE;
	bgfx::TextureHandle m_depthTexture  = BGFX_INVALID_HANDLE;
	bgfx::FrameBufferHandle m_rawFb[kMaxLevels];
	bgfx::FrameBufferHandle m_weightedFb[kMaxLevels];

	bgfx::bloom::Settings m_bloomSettings;
	bgfx::bloom::Plan m_bloomPlan;

	uint32_t m_width;
	uint32_t m_height;
	uint32_t m_debug;
	uint32_t m_reset;

	uint32_t m_oldWidth;
	uint32_t m_oldHeight;
	uint32_t m_oldLevelCount;
	uint32_t m_oldReset;

	int32_t m_scrollArea;
	float m_bloomGpuMsMax = 0.0f;

	entry::MouseState m_mouseState;

	const bgfx::Caps* m_caps;

	FrameTime m_frameTime;
};

} // namespace

ENTRY_IMPLEMENT_MAIN(
	  ExampleBloom
	, "38-bloom"
	, "Bloom."
	, "https://bkaradzic.github.io/bgfx/examples.html#bloom"
	);
