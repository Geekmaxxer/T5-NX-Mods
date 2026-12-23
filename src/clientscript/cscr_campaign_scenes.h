#pragma once
#include <string>

// Adjust source before compilation; do not alter the user's converted assets.
inline bool Scr_PatchKowloonInterrogationSource(std::string &source)
{
    static const char marker[] = "kisak_interrogation_player";
    if (source.find(marker) != std::string::npos)
        return false;
    // The stock event starts the next combat phase at 35 + 18 seconds, but
    // int_kowloon_b01_intro_player_out lasts 1758 / 30 = 58.6 seconds.
    // Kowloon stores its camera model in player.player_hands and deletes it
    // after Unlink()/ShowViewModel(). Wait for that actual handoff.
    static const char midway[] = "level waittill(\"interrogation_midway_through\");";
    static const char delay[] = "wait( 18 );";
    static const char transition[] = "level thread maps\\kowloon_gas_leak::event2();";
    static const char release[] = "flag_set( \"event2\" );";
    const auto once = [&source](const char *text) {
        const auto at = source.find(text);
        return at != std::string::npos && source.find(text, at + 1) == std::string::npos
            ? at : std::string::npos;
    };
    const auto mid = once(midway), wait = once(delay), start = once(transition), flag = once(release);
    if (mid == std::string::npos || wait == std::string::npos || start == std::string::npos ||
        flag == std::string::npos || !(mid < wait && wait < start && start < flag))
        return false; // Leave unknown/modded script bodies unchanged.
    source.insert(start, R"gsc(// Wait for the camera to unlink before releasing combat AI.
    kisak_interrogation_player = get_players()[0];
    while ( IsDefined( kisak_interrogation_player ) &&
            IsDefined( kisak_interrogation_player.player_hands ) )
        wait( 0.05 );

    )gsc");
    return true;
}

// Redemption: the Valkyrie Rockets (uwb_m220_tow_sp) are only dropped after
// tow_missile_guy reaches the "tow_fire" notetrack of his firing anim. If he
// is killed first, the stock script never drops them, and the pickup
// objective then reads the undefined level.tow_launcher. Drop them anyway
// when he dies before firing, run the drop on level so it outlives his
// corpse, and let the objective wait until the launcher exists.
inline bool Scr_PatchRedemptionTowSource(std::string &source)
{
    static const char marker[] = "kisak_tow_drop_if_killed";
    if (source.find(marker) != std::string::npos)
        return false;
    static const char watch[] = "self thread tow_missile_dropweapon_delete();";
    static const char fire[] = "self waittillmatch(\"single anim\", \"tow_fire\");";
    static const char drop[] = "self thread tow_missile_guy_drop_weapon();";
    static const char objective[] = "Objective_Position( level.curr_obj_num, level.tow_launcher.origin + (0,0,16) );";
    const auto once = [&source](const char *text) {
        const auto at = source.find(text);
        return at != std::string::npos && source.find(text, at + 1) == std::string::npos
            ? at : std::string::npos;
    };
    const auto w = once(watch), f = once(fire), d = once(drop), o = once(objective);
    if (w == std::string::npos || f == std::string::npos || d == std::string::npos || o == std::string::npos ||
        !(w < f && f < d))
        return false; // Leave unknown/modded script bodies unchanged.
    // Edit from the end of the file backwards so earlier offsets stay valid.
    std::string adjusted = source;
    const size_t terminator = adjusted.find('\0');
    if (terminator != std::string::npos)
        adjusted.resize(terminator); // compressed retail sources carry a trailing NUL
    adjusted += R"gsc(

// Drop the TOW if its carrier dies before firing it.
kisak_tow_drop_if_killed( guy )
{
	guy waittill( "death" );
	if ( !IsDefined( guy ) || !IsDefined( guy.kisak_tow_fired ) )
		level thread tow_missile_guy_drop_weapon();
}
)gsc";
    adjusted.replace(d, sizeof(drop) - 1, "level thread tow_missile_guy_drop_weapon();");
    adjusted.insert(f + sizeof(fire) - 1, "\n\tself.kisak_tow_fired = true;");
    adjusted.insert(w + sizeof(watch) - 1, "\n\tlevel thread kisak_tow_drop_if_killed( self );");
    // The edits above may have shifted the objective line; find it again.
    const size_t objectiveAt = adjusted.find(objective);
    if (objectiveAt == std::string::npos)
        return false;
    adjusted.insert(objectiveAt, "while ( !IsDefined( level.tow_launcher ) )\n\t\twait( 0.05 );\n\t");
    source.swap(adjusted);
    return true;
}

// Executive Order: the two guards Woods and the player knife walk in with
// animations of the same length. Guard 1's end starts the attack when the
// player is already in place, and arming the knife prompt on guard 2 ends the
// thread that holds him. If guard 1 has the lower entity number that is before
// guard 2's own end is handled, so nothing holds him and he walks off to his
// goal. Start the attack one tick later, when both are standing.
inline bool Scr_PatchExecutiveOrderKnifeSource(std::string &source)
{
    static const char ready[] = "flag_set( \"KARAMBIT_GUARDS_READY\" );";
    static const char wait[] = "wait( 0.05 ); /* kisak: guard 2 first */ ";
    const auto at = source.find(ready);
    if (at == std::string::npos || source.find(ready, at + 1) != std::string::npos ||
        source.find(wait) != std::string::npos)
        return false; // Leave unknown/modded script bodies unchanged.
    source.insert(at, wait);
    return true;
}

inline bool Scr_PatchCampaignSceneSource(const char *filename, std::string &source)
{
    const std::string name(filename);
    if (name == "maps/kowloon_interrogate.gsc")
        return Scr_PatchKowloonInterrogationSource(source);
    if (name == "maps/underwaterbase_rendezvous.gsc")
        return Scr_PatchRedemptionTowSource(source);
    if (name == "maps/flashpoint_e2.gsc")
        return Scr_PatchExecutiveOrderKnifeSource(source);
    return false;
}
