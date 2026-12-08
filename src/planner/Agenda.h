#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "planner/Planner.h"

// The agenda rows Today and 事项 share:
// which shape a row draws, in which state, and in what order rows come.
// Pure logic, no drawing (components/PlannerUi draws them).
namespace planner {

// Shape grammar: ○ the user's, □ BoBo's, ◇ between both, ▮ an event.
enum class Glyph : uint8_t { Human, Ai, Mixed, Event };
// Fill: hollow, hollow + centre dot, solid with a white tick.
enum class GlyphState : uint8_t { Todo, Doing, Done };

Glyph glyphOf(Origin origin);
// Events are bars; a proposal waiting for a yes is ◇ whoever wrote it; else
// the origin (rows from before origins existed read as the user's ○).
Glyph glyphOf(const Row& row);
GlyphState stateOf(const Row& row);

// "HH:MM" (or "H:MM") as minutes since midnight; -1 for anything else ("全天", "").
int clockMinutes(const std::string& time);

// Agenda order: proposals waiting for a yes first, then rows with a clock time
// by time, then the rest; stable, so the cloud's order holds within a group.
// agendaKey is the sort key (smaller first).
int agendaKey(const Row& row);
void sortAgenda(std::vector<const Row*>& rows);
void sortAgenda(std::vector<Row>& rows);

// One Today row: a task / event, a due reminder card (a ◇ row whose pills
// are the card's first two options), or BoBo's question (A2-2, an event row
// that opens the item's conversation).
struct AgendaEntry {
  const Row* row = nullptr;
  const Card* card = nullptr;
  const Ask* ask = nullptr;
};

// The Today page's rows: BoBo's questions first (newest first), then due cards,
// then today's events, tasks, the focus row and BoBo's jobs (jobRows) in agenda
// order, then the jobs BoBo has already delivered; each id once (an item BoBo
// asks about only as its question), leaving out what the focus slot already
// shows (`shown` ids), at most `limit`.
std::vector<AgendaEntry> todayAgenda(const Today& today, const std::vector<std::string>& shown, size_t limit);

// Something is still open today: an item (counted or listed, the focus row
// included), a proposal, a question of BoBo's, or a job BoBo has yet to do.
// False is a free day.
bool todayHasOpen(const Today& today);

// A2-2: BoBo waits for the user's answer on this row (turn = me, an open item): the row carries the
// 待你回答 mark and opens the item's conversation (SecretaryThreadActivity), on Today and in 事项.
bool awaitsAnswer(const Row& row);
// The Today ask rows' count pill (全部 N 个 -> 待你回复): only when there is more than one question.
bool showsAskCount(const Today& today);

// Items left today (the greeting's "还剩 N 件") and all of today's (left + done, "全部 N 件").
// BoBo's jobs are not items and never count.
int todayLeft(const Today& today);
int todayTotal(const Today& today);

}  // namespace planner
