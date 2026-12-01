#include "ui_manager.h"
#include "plugin_helpers.h"
#include "plugin_config.h"
#include "plugin_go_to_item.h"
#include "waila_functions.h"
#include "waila_fields.h"
#include "UI/icon_cache.h"
#include "UI/ui_draw.h"
#include "UI/ui_theme.h"
#include "UI/waila_card.h"
#include "Engine_classes.hpp"
#include "Engine_structs.hpp"
#include "Chimera_classes.hpp"
#include "Chimera_structs.hpp"
#include "ChimeraMassCommon_structs.hpp"
#include <cstdio>
#include <string>

namespace Waila::UI
{
	WailaUIManager* WailaUIManager::s_instance = nullptr;

	// ---------------------------------------------------------------------------
	// Static callbacks (C function pointers — access state via s_instance)
	// ---------------------------------------------------------------------------

	void WailaUIManager::OnTick(float deltaSeconds)
	{
		if (s_instance)
		{
			s_instance->Tick(deltaSeconds);
		}
	}

	void WailaUIManager::OnRenderWidget(IModLoaderImGui* imgui)
	{
		if (s_instance && imgui)
		{
			s_instance->RenderWidget(imgui);
		}
	}

	void WailaUIManager::OnGoKey(EModKey, EModKeyEvent)
	{
		if (s_instance)
		{
			s_instance->m_goRequested.store(true);
		}
	}

	// ---------------------------------------------------------------------------
	// Lifecycle
	// ---------------------------------------------------------------------------

	void WailaUIManager::Initialize(IPluginSelf* self)
	{
		LOG_DEBUG("WailaUIManager::Initialize: this=%p self=%p", this, self);
		s_instance = this;
		LOG_DEBUG("WailaUIManager::Initialize: s_instance set");

		if (!self)
		{
			LOG_ERROR("WailaUIManager::Initialize: self is null");
			return;
		}

		LOG_DEBUG("WailaUIManager::Initialize: self->config = %p", self->config);
		if (!self->config)
		{
			LOG_ERROR("WailaUIManager::Initialize: self->config is null, using default MaxDistance");
			return;
		}

		LOG_DEBUG("WailaUIManager::Initialize: reading settings from config");
		ApplySettings();
		LOG_DEBUG("WailaUIManager::Initialize: MaxDistance = %.1f, Scale = %.2f",
			m_maxDistance, m_scale);

		LOG_DEBUG("WailaUIManager::Initialize: complete");
	}

	void WailaUIManager::Shutdown()
	{
		LOG_DEBUG("WailaUIManager::Shutdown begin");

		Disable();
		s_instance = nullptr;

		LOG_DEBUG("WailaUIManager::Shutdown complete");
	}

	void WailaUIManager::Enable(IPluginSelf* self)
	{
		LOG_INFO("WailaUIManager: Enabling Waila UI Manager...");
		if (m_self || !self)
		{
			return;
		}

		m_self = self;

		// Register engine tick for raycasting
		if (m_self->hooks)
		{
			RegisterGoKey();

			if (m_self->hooks->Engine)
			{
				m_self->hooks->Engine->RegisterOnTick(&WailaUIManager::OnTick);
			}

			// Register persistent HUD widget and listen for live config changes
			if (m_self->hooks->UI)
			{
				Waila::UI::Icons::Init();
				RegisterMainWidget();

				m_self->hooks->UI->RegisterOnConfigChanged(m_self, &OnConfigChanged);
			}
		}
	}

	void WailaUIManager::Disable()
	{
		if (!m_self)
		{
			return;
		}

		LOG_DEBUG("WailaUIManager::Disable begin");

		if (m_self->hooks)
		{
			if (m_self->hooks->Engine)
			{
				m_self->hooks->Engine->UnregisterOnTick(&WailaUIManager::OnTick);
			}

			UnregisterGoKey();

			// Go to Item is game thread only. A RELOAD shuts down on it; process exit
			// does not, and then the places go with Go to Item's own shutdown.
			if (m_self->hooks->Engine && m_self->hooks->Engine->IsGameThread && m_self->hooks->Engine->IsGameThread())
				CloseGoPlaces(true);

			if (m_self->hooks->UI)
			{
				UnregisterMainWidget();

				// No stale card after a reload.
				{
					std::lock_guard<std::mutex> lock(m_infoMutex);
					m_pendingCard.Clear();
				}
				Waila::RailDetector::Reset();

				m_self->hooks->UI->UnregisterOnConfigChanged(m_self, &OnConfigChanged);
			}
		}

		m_self = nullptr;
	}

	// ---------------------------------------------------------------------------
	// Helpers
	// ---------------------------------------------------------------------------

	void WailaUIManager::ClampSettings()
	{
		if (m_scale < 0.5f) m_scale = 0.5f;
		if (m_scale > 3.0f) m_scale = 3.0f;
		if (m_opacity < 0.1f) m_opacity = 0.1f;
		if (m_opacity > 1.0f) m_opacity = 1.0f;
	}

	// Full read from the ini. Only for startup — live edits come through
	// OnConfigChanged, which is given the new value directly.
	void WailaUIManager::ApplySettings()
	{
		m_maxDistance           = WailaPluginConfig::Config::GetMaxDistance();
		m_scale                 = WailaPluginConfig::Config::GetScale();
		m_opacity               = WailaPluginConfig::Config::GetOpacity();
		m_showDescriptions      = WailaPluginConfig::Config::ShouldRenderDescriptions();
		m_goEnabled.store(WailaPluginConfig::Config::IsGoToTargetEnabled());

		ClampSettings();
		Card::SetShowDescriptions(m_showDescriptions);
	}

	void WailaUIManager::UpdateWindowHints(float width, float height)
	{
		m_widgetHints.width   = width;
		m_widgetHints.height  = height;
		m_widgetHints.pos_x   = -1.f;   // let the player place it
		m_widgetHints.pos_y   = -1.f;
		m_widgetHints.pivot_x = 0.f;
		m_widgetHints.pivot_y = 0.f;
		m_widgetHints.size_cond = 0;    // Always — a scale change lands immediately
		m_widgetHints.pos_cond  = 1;    // FirstUseEver

		// NoBackground matters: the card is drawn by hand, so ImGui's own window
		// frame would sit around it as a second, larger box.
		//
		// No NoSavedSettings, and pos_x/pos_y stay negative so the ModLoader never
		// calls SetNextWindowPos: between them, wherever the player drags the card
		// is what ImGui writes to its ini and restores next launch.
		//
		// ImGui's move handling stays on, so the card drags by its body whenever the
		// ModLoader UI (F2) has a cursor up. The render callback reserves the content
		// region with an ID-less Dummy, which keeps every pixel of the card a drag
		// handle rather than a widget.
		m_widgetHints.extra_window_flags = PluginWindowFlags_NoTitleBar
		                                 | PluginWindowFlags_NoResize
		                                 | PluginWindowFlags_NoScrollbar
		                                 | PluginWindowFlags_NoBackground;
	}

	void WailaUIManager::RegisterMainWidget()
	{
		if (!m_self || !m_self->hooks || !m_self->hooks->UI || m_widgetHandle)
			return;

		// Seeded with the smallest card so the first frame is never over-sized;
		// Tick replaces this the moment there is something to show.
		UpdateWindowHints(300.f * m_scale, 110.f * m_scale);

		m_widgetDesc.name        = "WAILA";
		m_widgetDesc.renderFn    = &WailaUIManager::OnRenderWidget;
		m_widgetDesc.windowHints = &m_widgetHints;

		m_widgetHandle = m_self->hooks->UI->RegisterWidget(&m_widgetDesc);
		if (!m_widgetHandle)
		{
			LOG_ERROR("WailaUIManager: failed to register the WAILA card widget");
			return;
		}

		m_self->hooks->UI->SetWidgetVisible(m_widgetHandle, false);
		m_widgetVisible = false;
	}

	void WailaUIManager::UnregisterMainWidget()
	{
		if (!m_self || !m_self->hooks || !m_self->hooks->UI || !m_widgetHandle)
			return;

		m_self->hooks->UI->UnregisterWidget(m_widgetHandle);
		m_widgetHandle  = nullptr;
		m_widgetVisible = false;
	}

	// The loader follows a rebind on the config page and keeps the name given
	// here as the one to unregister with, so the name is stored as registered.
	void WailaUIManager::RegisterGoKey()
	{
		if (!m_self || !m_self->hooks || !m_self->hooks->Input)
			return;

		WailaPluginConfig::Config::GetGoToTargetKey(m_goKeyName, sizeof(m_goKeyName));
		if (m_goKeyName[0])
			m_self->hooks->Input->RegisterKeybindByName(m_goKeyName, EModKeyEvent::Pressed, &WailaUIManager::OnGoKey);
	}

	void WailaUIManager::UnregisterGoKey()
	{
		if (m_self && m_self->hooks && m_self->hooks->Input && m_goKeyName[0])
			m_self->hooks->Input->UnregisterKeybindByName(m_goKeyName, EModKeyEvent::Pressed, &WailaUIManager::OnGoKey);
		m_goKeyName[0] = 0;
		m_goRequested.store(false);
	}

	// Game thread, from Tick. Go to Item follows the actor itself through its own
	// weak reference, so nothing here outlives the tick. It is fetched on every use
	// because a RELOAD can replace it; without it, without the place calls (an
	// older Go to Item) or while a host has it off, the press does nothing. A
	// GOTO_UNKNOWN_TARGET answer is treated the same: nothing is tracked.
	//
	// A press adds a place and leaves it alone: it stays until the player unticks
	// it in Go to Item, or CloseGoPlaces closes it. A building that already has one
	// gets no second.
	void WailaUIManager::StartGoPlace(const Waila::UI::CardModel& card, SDK::AActor* actor, Target kind)
	{
		const GoToItemApi* api = GoToItem::GetIfOn();
		if (!api || !GOTOITEM_HAS(api, TrackPlace) || !GOTOITEM_HAS(api, UntrackPlace))
			return;

		// Drop the keys Go to Item no longer has (unticked, arrived, a save loaded).
		// IsTrackedTarget comes before TrackPlace in the table, so it is there too.
		for (size_t i = 0; i < m_goPlaces.size();)
		{
			const int32_t tracked = api->IsTrackedTarget(GOTO_KIND_PLACE, std::to_string(m_goPlaces[i].key).c_str());
			if (tracked == 0 || tracked == GOTO_UNKNOWN_TARGET)
				m_goPlaces.erase(m_goPlaces.begin() + i);
			else
				++i;
		}

		const SDK::FVector at = actor->K2_GetActorLocation();

		// Two buildings never stand in the same place, so the position says whether
		// this one is marked already, even when the actor behind it was swapped. A
		// rail connection's actor location may be a path point several rails share,
		// so a rail is told apart by its actor slot instead.
		constexpr double kSameBuildingCm = 100.0;
		for (const GoPlace& have : m_goPlaces)
		{
			if (kind == Target::Rail || have.kind == Target::Rail)
			{
				if (kind == have.kind && actor->Index == have.actorIndex)
					return;
				continue;
			}
			const double dx = have.x - at.X, dy = have.y - at.Y, dz = have.z - at.Z;
			if (dx * dx + dy * dy + dz * dz <= kSameBuildingCm * kSameBuildingCm)
				return;
		}
		if (m_goPlaces.size() >= kMaxGoPlaces)
			return;

		GoToPlace place = {};
		place.size = sizeof(GoToPlace);
		snprintf(place.name, sizeof(place.name), "%s", card.title.c_str());
		place.x           = at.X;
		place.y           = at.Y;
		place.z           = at.Z;
		place.actorIndex  = actor->Index;   // Go to Item re-checks the slot and class every tick
		place.actorSerial = 0;              // the engine hands most actors no serial
		// A production building shows the item it makes, as Go to Item's own mark
		// for that item does. Without one the mark shows the title's first letter.
		snprintf(place.iconItemKey, sizeof(place.iconItemKey), "%s", card.outputItemKey.c_str());

		uint64_t key = 0;
		const int32_t result = api->TrackPlace(&place, &key);
		if (result == GOTO_OK)
			m_goPlaces.push_back({ key, kind, at.X, at.Y, at.Z, actor->Index });
	}

	// Closes WAILA's places: all of them, or only those whose card's feature is off.
	// A place already gone from Go to Item (GOTO_UNKNOWN_TARGET) counts as closed.
	void WailaUIManager::CloseGoPlaces(bool all)
	{
		if (m_goPlaces.empty())
			return;

		// Nothing to close: leave Go to Item alone (this runs every tick).
		bool any = all;
		for (size_t i = 0; !any && i < m_goPlaces.size(); ++i)
			any = !TargetOn(m_goPlaces[i].kind);
		if (!any)
			return;

		// Keep the keys until the call got through: a place left open while Go to Item
		// is off is still open when it comes back, and must stay closable.
		const GoToItemApi* api = GoToItem::GetIfOn();
		if (!api || !GOTOITEM_HAS(api, UntrackPlace))
			return;

		for (size_t i = 0; i < m_goPlaces.size();)
		{
			if ((all || !TargetOn(m_goPlaces[i].kind)) && api->UntrackPlace(m_goPlaces[i].key) != GOTO_OFF)
				m_goPlaces.erase(m_goPlaces.begin() + i);
			else
				++i;
		}
	}

	// The feature a card is behind. Go To Target has none of its own: it points
	// at what a card shows, so it is on while that card's feature is.
	bool WailaUIManager::TargetOn(Target kind)
	{
		switch (kind)
		{
		case Target::Crafter:       return Waila::Features::ShowCrafters();
		case Target::Storage:       return Waila::Features::ShowItems();
		case Target::Power:         return Waila::Features::ShowBuildings();
		case Target::CoolerActive:  return Waila::Features::ShowBuildings();
		case Target::CoolerPassive: return Waila::Features::ShowBuildings();
		case Target::Sender:        return Waila::Features::ShowPackageTransport();
		case Target::Receiver:      return Waila::Features::ShowItems();
		case Target::Rail:          return Waila::Features::ShowRailSources() || Waila::Features::ShowDroneRails();
		default:                    return false;
		}
	}

	namespace
	{
		bool ParseConfigBool(const char* value)
		{
			return value && (_stricmp(value, "true") == 0 ||
			                 _stricmp(value, "yes")  == 0 ||
			                 strcmp(value, "1") == 0);
		}
	}

	void WailaUIManager::OnConfigChanged(const char* section, const char* key, const char* newValue)
	{
		if (!s_instance || !section || !key || !newValue) return;
		if (strcmp(section, "WAILA") != 0) return;

		// The ModLoader fires this the moment the value changes in memory and only
		// writes the ini when the widget is released, so re-reading the config here
		// would hand back the *previous* setting — the edit would appear to take
		// two changes to land. Take the value from the callback instead.
		if      (strcmp(key, "Max Distance") == 0) s_instance->m_maxDistance = strtof(newValue, nullptr);
		else if (strcmp(key, "Scale")        == 0) s_instance->m_scale       = strtof(newValue, nullptr);
		else if (strcmp(key, "Opacity")      == 0) s_instance->m_opacity     = strtof(newValue, nullptr);
		else if (strcmp(key, "Go To Target") == 0)
		{
			s_instance->m_goEnabled.store(ParseConfigBool(newValue));
			return;
		}
		else if (strcmp(key, "Render Building Descriptions") == 0)
		{
			s_instance->m_showDescriptions = ParseConfigBool(newValue);
			Card::SetShowDescriptions(s_instance->m_showDescriptions);
		}
		else return;   // not a setting that changes how the card looks

		s_instance->ClampSettings();

		// Size and colour changes land on their own — the next Tick re-measures the
		// card and pushes the new hints, and the window flags never vary.
		s_instance->UpdateWindowHints(s_instance->m_widgetHints.width, s_instance->m_widgetHints.height);
	}

	// ---------------------------------------------------------------------------
	// Per-frame tick: raycast then update widget visibility
	// ---------------------------------------------------------------------------

	void WailaUIManager::Tick(float deltaSeconds)
	{
		if (!m_self)
		{
			return;
		}

		// Go To Target. A press is consumed every tick, so one made while it cannot
		// act does not wait for later. A place is closed only when the switch is
		// turned off or when its card's feature goes off: looking away or a card
		// that hides leaves it be.
		// A press made while the loader overlay is open is dropped: the cursor is
		// the overlay's and the camera is frozen, so there is nothing to aim at.
		// The same goes for the Escape menu and any screen with the game's cursor
		// up (the map, the inventory): the default key is the game's ping button there.
		bool goRequested = m_goRequested.exchange(false);
		if (goRequested && m_self->hooks)
		{
			if (m_self->hooks->UI && m_self->hooks->UI->IsOverlayOpen())
				goRequested = false;
			else if (m_self->hooks->GameMenu
				&& (m_self->hooks->GameMenu->GetUIState() & (PLUGIN_UI_PAUSE_MENU | PLUGIN_UI_CURSOR_UP)))
				goRequested = false;
		}
		CloseGoPlaces(!m_goEnabled.load());

		// With every card off there is nothing to aim at. Drop what the last
		// card left, once, so nothing stale shows when one comes back.
		if (!Waila::Features::ShowAnyCard())
		{
			if (!m_cardsIdle)
			{
				m_cardsIdle = true;
				{
					std::lock_guard<std::mutex> lock(m_infoMutex);
					m_pendingCard.Clear();
				}
				Waila::RailDetector::Reset();
				if (m_widgetVisible && m_self->hooks && m_self->hooks->UI && m_widgetHandle)
				{
					m_self->hooks->UI->SetWidgetVisible(m_widgetHandle, false);
					m_widgetVisible = false;
				}
			}
			return;
		}
		m_cardsIdle = false;

		RailDetector::SampleRates(deltaSeconds);

		Waila::Core::RaycastHit hit;
		Waila::CrafterInfo  info;
		Waila::StorageInfo  storageInfo;
		Waila::PowerInfo    powerInfo;
		Waila::CoolerActiveInfo  coolerActiveInfo;
		Waila::CoolerPassiveInfo coolerPassiveInfo;
		Waila::CargoSenderInfo   cargoSenderInfo;
		Waila::CargoReceiverInfo cargoReceiverInfo;
		Waila::RailInfo          railInfo;

		// Perform raycast and extract info immediately (while actor pointer is valid)
		// PerformRaycast always fills hit.rayStart/rayEnd even on a miss, so we can visualise both cases.
		bool bHit = m_raycaster.PerformRaycast(m_maxDistance, hit);
		Target aimed = Target::None;
		if (bHit && hit.actor)
		{
			// A card whose parts are not all on shows nothing; the hit is still
			// that kind of building, so it does not fall through to another card.
			if (Waila::CrafterDetector::IsCrafter(hit.actor))
			{
				aimed = Target::Crafter;
				if (Waila::Features::ShowCrafters())
					Waila::CrafterDetector::GetCrafterInfo(hit.actor, info);
			}
			else if (Waila::StorageDetector::IsStorage(hit.actor))
			{
				aimed = Target::Storage;
				if (Waila::Features::ShowItems())
					Waila::StorageDetector::GetStorageInfo(hit.actor, storageInfo);
			}
			else if (Waila::PowerDetector::IsGenerator(hit.actor))
			{
				aimed = Target::Power;
				if (Waila::Features::ShowBuildings())
					Waila::PowerDetector::GetPowerInfo(hit.actor, powerInfo);
			}
			else if (Waila::CoolerActiveDetector::IsCoolerActive(hit.actor))
			{
				aimed = Target::CoolerActive;
				if (Waila::Features::ShowBuildings())
					Waila::CoolerActiveDetector::GetCoolerActiveInfo(hit.actor, coolerActiveInfo);
			}
			else if (Waila::CoolerPassiveDetector::IsCoolerPassive(hit.actor))
			{
				aimed = Target::CoolerPassive;
				if (Waila::Features::ShowBuildings())
					Waila::CoolerPassiveDetector::GetCoolerPassiveInfo(hit.actor, coolerPassiveInfo);
			}
			else if (Waila::CargoSenderDetector::IsSender(hit.actor))
			{
				aimed = Target::Sender;
				if (Waila::Features::ShowPackageTransport())
					Waila::CargoSenderDetector::GetSenderInfo(hit.actor, cargoSenderInfo);
			}
			else if (Waila::CargoReceiverDetector::IsReceiver(hit.actor))
			{
				aimed = Target::Receiver;
				if (Waila::Features::ShowItems())
					Waila::CargoReceiverDetector::GetReceiverInfo(hit.actor, cargoReceiverInfo);
			}
			else if (Waila::RailDetector::IsRail(hit.actor))
			{
				aimed = Target::Rail;
				if (Waila::Features::ShowRailSources() || Waila::Features::ShowDroneRails())
					Waila::RailDetector::GetRailInfo(hit.actor, railInfo);
			}
		}

		// Fold whatever was detected into the card model. This is the only place
		// engine pointers are read for display — everything downstream of here is
		// strings and image ids, so the render thread can never chase an
		// actor that has since been destroyed.
		Waila::UI::CardModel card;
		if (info.IsValid())                   Waila::UI::Card::FromCrafter(info, card);
		else if (storageInfo.IsValid())       Waila::UI::Card::FromStorage(storageInfo, card);
		else if (powerInfo.IsValid())         Waila::UI::Card::FromPower(powerInfo, card);
		else if (coolerActiveInfo.IsValid())  Waila::UI::Card::FromCoolerActive(coolerActiveInfo, card);
		else if (coolerPassiveInfo.IsValid()) Waila::UI::Card::FromCoolerPassive(coolerPassiveInfo, card);
		else if (cargoSenderInfo.IsValid())   Waila::UI::Card::FromCargoSender(cargoSenderInfo, card);
		else if (cargoReceiverInfo.IsValid()) Waila::UI::Card::FromCargoReceiver(cargoReceiverInfo, card);
		else if (railInfo.IsValid())          Waila::UI::Card::FromRail(railInfo, card);

		if (goRequested && m_goEnabled.load() && card.valid && bHit && hit.actor && TargetOn(aimed))
			StartGoPlace(card, hit.actor, aimed);

		// Size the window to exactly what the card will paint, at the current scale.
		const bool hasCard = card.valid;
		if (hasCard)
		{
			float cardW = 0.f, cardH = 0.f;
			Waila::UI::Card::Measure(card, m_scale, m_fontSize.load(), cardW, cardH);
			UpdateWindowHints(cardW, cardH);
		}

		// Store the card and debug ray under lock for the render thread
		{
			std::lock_guard<std::mutex> lock(m_infoMutex);
			m_pendingCard        = std::move(card);
			m_debugRay.start     = hit.rayStart;
			m_debugRay.end       = hit.rayEnd;
			m_debugRay.hit       = bHit;
			m_debugRay.valid     = true;
		}

		if (m_self->hooks && m_self->hooks->UI && m_widgetHandle)
		{
			if (hasCard != m_widgetVisible)
			{
				m_self->hooks->UI->SetWidgetVisible(m_widgetHandle, hasCard);
				m_widgetVisible = hasCard;
			}
		}
	}

	// ---------------------------------------------------------------------------
	// Widget render — called by mod loader when widget is visible
	// ---------------------------------------------------------------------------

	void WailaUIManager::RenderWidget(IModLoaderImGui* imgui)
	{
		try
		{
			if (!imgui || !m_self)
				return;

			Waila::UI::CardModel card;
			{
				std::lock_guard<std::mutex> lock(m_infoMutex);
				card = m_pendingCard;
			}

			if (!card.valid)
				return;

			// Draw over the whole window rect rather than the padded content
			// region -- with NoBackground the padding is just dead transparent
			// margin, and the card should fill what the size hint asked for.
			float wx = 0.f, wy = 0.f, ww = 0.f, wh = 0.f;
			imgui->GetWindowPos(&wx, &wy);
			imgui->GetWindowSize(&ww, &wh);
			if (ww <= 1.f || wh <= 1.f)
				return;

			// Still reserve the content region so ImGui keeps the window sized and
			// leaves the body draggable when the overlay is unlocked.
			float aw = 0.f, ah = 0.f;
			imgui->GetContentRegionAvail(&aw, &ah);
			if (aw > 0.f && ah > 0.f)
				imgui->Dummy(aw, ah);

			// The game thread sizes the window from the font the last frame drew with, so the
			// first frame of a card shown after a font change is measured at the old font.
			m_fontSize.store(imgui->GetFontSize());

			const Waila::UI::Palette pal = Waila::UI::Theme::Build(card.accent, m_opacity);
			const Waila::UI::Rect    rect{ wx, wy, wx + ww, wy + wh };

			Waila::UI::Card::Draw(imgui, imgui->GetWindowDrawList(), card, pal, m_scale, rect);
		}
		catch (const std::exception& e)
		{
			LOG_ERROR("WailaUIManager::RenderWidget: caught exception: %s", e.what());
		}
		catch (...)
		{
			LOG_ERROR("WailaUIManager::RenderWidget: caught unknown exception");
		}
	}
}
