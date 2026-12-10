#pragma once

// Door mode (doorsign fork): while the reader sits in its holder at the office,
// it shows screens pushed by the status server instead of sleeping.
namespace doormode {

// Sleep path, before any sleep preparation. Runs a door session when the reader
// is at the office: returns true when the owner went back to reading (the caller
// resets its inactivity timer and repaints), false to continue normal sleep.
// A scheduled sleep from the server does not return.
bool runIfAtOffice();

// Boot, after the display is up: after a timer wake from scheduled door sleep,
// continues the door session. Returns true when the caller should go to normal
// sleep (office network gone); false to continue booting.
bool resumeAfterScheduledWake();

// True while the caller continues to normal sleep after a resumed session
// (no activity exists yet, so the sleep path keeps the saved reader state).
bool continuingAfterSession();

// Boot, when a power-button wake was not held long enough: if the reader was in
// scheduled door sleep, goes back to it instead of powering off. Otherwise returns.
void returnToScheduledSleepIfPending();

}  // namespace doormode
