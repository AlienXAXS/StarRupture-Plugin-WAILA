#pragma once

#include "plugin_interface.h"
#include <vector>
#include "Core/raycaster.h"
#include "crafter_detector.h"
#include "storage_detector.h"
#include "power_detector.h"
#include "cooler_active_detector.h"
#include "cooler_passive_detector.h"
#include "cargo_sender_detector.h"
#include "cargo_receiver_detector.h"
#include "rail_detector.h"
#include "UI/card_model.h"
#include "Engine_structs.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// Forward declarations to avoid including heavy SDK headers here
namespace SDK
{
	class AActor;
}

namespace Waila::UI
{
	class WailaUIManager
	{
	public:
		// What a card was built for, which says the feature it is behind.
		enum class Target : uint8_t
		{
			None, Crafter, Storage, Power, CoolerActive, CoolerPassive, Sender, Receiver, Rail
		};

		WailaUIManager() = default;
		~WailaUIManager() = default;

		void Initialize(IPluginSelf* self);
		void Shutdown();

		// Enable/disable without destroying — used for per-map activation
		void Enable(IPluginSelf* self);
		void Disable();

		// Called by the static engine tick callback every frame
		void Tick(float deltaSeconds);

	private:
		// ── WAILA info card ──────────────────────────────────────────────────
		void RenderWidget(IModLoaderImGui* imgui);

		void RegisterMainWidget();
		void UnregisterMainWidget();

		// ── Go To Target ─────────────────────────────────────────────────────
		// Hands the aimed building to the Go to Item plugin as a place.
		void RegisterGoKey();
		void UnregisterGoKey();
		void StartGoPlace(const Waila::UI::CardModel& card, SDK::AActor* actor, Target kind);
		void CloseGoPlaces(bool all);
		static bool TargetOn(Target kind);
		void UpdateWindowHints(float width, float height);

		// Full read from the ini, for startup only.
		void ApplySettings();
		void ClampSettings();

		// ── Static C-linkage callbacks for plugin API ────────────────────────
		static void OnTick(float deltaSeconds);
		static void OnRenderWidget(IModLoaderImGui* imgui);
		static void OnGoKey(EModKey key, EModKeyEvent event);

		static void OnConfigChanged(const char* section, const char* key, const char* newValue);

		// ── State ────────────────────────────────────────────────────────────
		IPluginSelf* m_self = nullptr;
		float m_maxDistance = 256.f;

		// Card presentation, refreshed from config on change.
		float m_scale            = 1.f;
		std::atomic<float> m_fontSize{ 15.f };   // the overlay font, as RenderWidget last saw it
		float m_opacity          = 0.92f;
		bool  m_showDescriptions = true;

		WidgetHandle      m_widgetHandle     = nullptr;
		bool              m_widgetVisible    = false;
		bool              m_cardsIdle        = false;   // Tick: every card is off, nothing is being aimed at
		PluginWidgetDesc  m_widgetDesc       = {};
		PluginWindowHints m_widgetHints      = {};

		Waila::Core::WailaRaycastSystem m_raycaster;

		// Go To Target. The key callback only raises m_goRequested; the next Tick
		// (game thread) reads the aimed actor and calls Go to Item.
		std::atomic<bool> m_goEnabled{ true };
		std::atomic<bool> m_goRequested{ false };
		char              m_goKeyName[64] = {};   // as registered; the loader unregisters by it

		// Tick only: the places WAILA handed to Go to Item, kept to close them when
		// the switch or their card's feature goes off. Not a table of what is
		// tracked: Go to Item owns that, and a key it dropped is pruned on the next press.
		struct GoPlace
		{
			uint64_t key;
			Target   kind;           // the card it started from
			double   x, y, z;        // the building's position, to not mark it twice
			int32_t  actorIndex;     // a rail has no position of its own: it is told apart by this
		};
		static constexpr size_t kMaxGoPlaces = 16;
		std::vector<GoPlace> m_goPlaces;

		// Built by Tick (game thread), consumed by RenderWidget (render thread).
		// The model holds no engine pointers, so the render side never touches a
		// UObject that may have gone away since the raycast.
		std::mutex           m_infoMutex;
		Waila::UI::CardModel m_pendingCard;

		// Debug ray for HUD visualisation
		struct DebugRay
		{
			SDK::FVector start;
			SDK::FVector end;
			bool         hit   = false;
			bool         valid = false;
		};
		DebugRay m_debugRay;

		// Singleton pointer used by static callbacks
		static WailaUIManager* s_instance;
	};
}
