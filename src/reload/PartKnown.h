#pragma once
// Plans that come with the mod (docs/RELOAD-PARTS.md "Every gun"), so that a common weapon has its own rack from the first
// reload on. Every number in here was measured by our own watch (PartWatch.h) while the weapon was reloaded in front of it, and is
// what PartPlan.h made of that; nothing is out of the game's files, and no name of its is in here. A row is used only while the
// weapon in the hand has the very skeleton, magazine and reload time it was measured with; what the player's PC has learned itself
// goes before it, and `parts learn` puts it aside.
//
// To add one: play with it until rubiconvr_reload_plans.txt has the weapon, look at its rack in the headset, and copy the lines
// from `weapon` to `end` without `model` and without the bones' names.
//
// Pure: part_plan_selftest reads every row.
namespace rv::reload::plans {

inline constexpr const char* kKnown = R"(
# The first rifle, right arm. Runs 73 to 78 were played with exactly this plan.
weapon 10020100
arm right
skeleton 7 41FCE4A1
size 30
seconds 1.5
stands 0 0 0 -0.0027812 -0.70706 -0.0027806 0.70712
closes_at 0.933
magazine 3
magazine_in 1.4666 -0.37508 -8.8208e-05 -0.0027813 -0.70708 -0.0027806 0.70712
well 1.4666 -0.37508 -8.8208e-05
into 0.0078657 0.99997 0
part press
  bone 6
  shut 0.052489 0.54908 0 -0.0027813 -0.70708 -0.0027806 0.70712
  open 0.51747 0.79384 0 -0.0027813 -0.70708 -0.0027806 0.70712
  along -0.88489 -0.46579 5.3557e-05
  travel 0.52547
  touch 0.51747 0.79384 0
  touch_sure 0.6
  starts_at 0.21236
  open_at 0.3457
  closes_at 0.933
  shut_at 1
end
)";

}  // namespace rv::reload::plans
