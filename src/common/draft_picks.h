#pragma once

// HC27: the real owners of a career's 2028 draft picks.
//
// A new career takes its draft picks (the DRPK table: the next two drafts) from a template on the
// disc, which tools/roster_import/career_picks.py replaces with the real 2027 trades (hc27\disc).
// A pre-season start makes the draft after that, 2028, itself, with every team holding its own
// picks; hc27\draft_picks.txt lists the trades of 2028 picks, which the career gets when it is
// first saved: in memory (ApplyDraftPickTrades, so the rest of the session has them) and in the save
// file once written (ApplyDraftPickTradesToSave: the game may write a copy of its database made before
// the first could reach it).
//
// The same pass gives the teams their real dead money. A career keeps each team's salary cap penalties
// for this season and the next (TEAM TCP0 and TCP1, $10,000s), which the game adds to when a team
// releases a player, but starts with none. hc27\dead_money.txt (tools/roster_import/dead_money.py)
// lists each team's penalties for the two seasons and all it really has charged against it this season;
// a career's team table gets them while no team has a penalty for this season yet (so once), this
// season's being what of those charges the team salary the career starts with does not cover, so that
// the team's cap room is its real cap space.

#include <filesystem>

namespace hc09::edition
{
    // Called when the game creates a career save, before it writes the career. Finds the careers'
    // pick tables in guest memory and applies the 2028 trades to one whose next draft is 2027 and
    // whose 2028 picks all still belong to their own teams (so once, and never after the user has
    // traded any), and the dead money to its team table. Does nothing in HC09.
    void ApplyDraftPickTrades();

    // Called when the game closes a career save it wrote: the same for the saved file (its pick and team
    // tables, their CRCs and the save's checksums). Does nothing in HC09.
    void ApplyDraftPickTradesToSave(const std::filesystem::path& file);
}
