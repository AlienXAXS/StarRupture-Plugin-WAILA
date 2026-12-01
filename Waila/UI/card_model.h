#pragma once

#include "plugin_interface.h"
#include "ui_theme.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Waila
{
	struct CrafterInfo;
	struct StorageInfo;
	struct PowerInfo;
	struct CoolerActiveInfo;
	struct CoolerPassiveInfo;
	struct CargoSenderInfo;
	struct CargoReceiverInfo;
	struct RailInfo;
}

namespace Waila::UI
{
	// An icon with a number under or beside it — an ingredient, a product, or a
	// stack sitting in a container.
	struct FlowSlot
	{
		PluginImageId       icon = 0;
		std::string         label;
		Health              tone = Health::Idle;
		bool                dim  = false;   // input the machine is short of
		std::string         rate;           // "N/min" needed at full speed, drawn above the tile; empty for none
		std::string         shortage;       // "short N/min", drawn under the tile; empty when nothing is missing
	};

	// A figure with a short caption, used by buildings that have no recipe to draw.
	struct StatCell
	{
		std::string value;
		std::string label;
		Health      tone = Health::Idle;
	};

	// One line of a drone rail's card: an item's name with its icon, or a line
	// under it (where it comes from and goes, what is stored, its totals).
	struct RateRow
	{
		// What stands in the icon column in front of the text.
		enum class Lead : uint8_t { Icon, Bullet, None };

		// A stretch of `name` drawn in a health colour instead of the plain one:
		// byte offsets, end exclusive.
		struct Span
		{
			size_t begin = 0;
			size_t end   = 0;
			Health tone  = Health::Idle;
		};

		PluginImageId       icon = 0;
		std::string         name;
		bool                wrap = false;   // a long line continues on the next one instead of being cut
		Lead                lead = Lead::Icon;
		std::vector<Span>   spans;          // coloured stretches of `name`, in order
	};

	// Everything the card needs for one frame, with every engine pointer already
	// resolved to an image id or a string.
	//
	// This is the hand-off between threads: built on the game thread where the
	// actor is alive, then copied under the manager's mutex and read by the
	// render callback. It deliberately holds no UObject pointers.
	struct CardModel
	{
		bool   valid  = false;
		Accent accent = Accent::Crafter;

		PluginImageId buildingIcon = 0;

		std::string title;        // building name
		std::string titleNote;    // muted, right after the title
		std::string chip;         // left chip — speed multiplier and the like
		std::string statusText;   // right chip
		Health      status = Health::Idle;   // colours the right chip and its dot

		float progress      = 0.0f;
		bool  progressValid = false;

		// Flow body — inputs, the building in its ring, then the product.
		bool                  hasFlow   = false;
		std::vector<FlowSlot> inputs;
		bool                  hasOutput = false;
		FlowSlot              output;
		std::string           outputName;    // drawn under the product's icon
		std::string           outputItemKey; // the product's unique item name; empty when none
		std::string           rateValue;     // "24"
		std::string           rateUnit;      // "/min"
		std::string           rateSub;       // "5.0s cycle"

		// Stat body — for buildings with nothing to craft.
		std::vector<FlowSlot> stock;      // every entry has an icon
		int32_t               stockMore = 0;   // kinds held that didn't fit the grid
		std::vector<StatCell> stats;

		// Rate body: what a drone rail's sources make. `ratesNote` stands in when
		// there is nothing to list.
		bool                  hasRates = false;
		std::vector<RateRow>  rates;
		std::string           ratesNote;

		std::string footLeft;
		std::string footRight;
		std::string description;   // only populated when enabled in config

		void Clear() { *this = CardModel{}; }
	};

	// Builders. Game thread only — they name icons to the image library.
	namespace Card
	{
		// Mirrors the config flag. Set by the UI manager -- reading the ini from
		// here would lag a live toggle by one edit.
		void SetShowDescriptions(bool show);

		void FromCrafter      (const Waila::CrafterInfo&       info, CardModel& out);
		void FromStorage      (const Waila::StorageInfo&       info, CardModel& out);
		void FromPower        (const Waila::PowerInfo&         info, CardModel& out);
		void FromCoolerActive (const Waila::CoolerActiveInfo&  info, CardModel& out);
		void FromCoolerPassive(const Waila::CoolerPassiveInfo& info, CardModel& out);
		void FromCargoSender  (const Waila::CargoSenderInfo&   info, CardModel& out);
		void FromCargoReceiver(const Waila::CargoReceiverInfo& info, CardModel& out);
		void FromRail         (const Waila::RailInfo&          info, CardModel& out);
	}
}
