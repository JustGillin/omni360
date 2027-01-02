#ifndef BEHIND_H
#define BEHIND_H

// ---------------------------------------------------------------------------
// Small jobs done behind the page
// ---------------------------------------------------------------------------
//
// A drive that's asleep, or busy with a download, takes from 20 ms to over a
// second to answer the smallest question - is this file there, how much is
// free - and a page that waits for the answer stands still meanwhile. So the
// thread that draws doesn't ask: it hands the question to the one thread
// here, goes on with the answer it had, and takes the new one when it's there.
//
// For short things only, as they're done one after another: anything that
// takes seconds has a thread of its own.

typedef void (*BehindJob)(void *with);

// Does job(with) on that thread, after the ones given before it. What `with`
// points to is the job's until it says it's done. If there's no thread, or
// too many are waiting, it's done here instead, before this returns: always
// done, either way.
void RunBehind(BehindJob job, void *with);

// How a job says its answer is there, and how the page asks: 0 until then.
// The console's cores can see each other's writes in another order than they
// were made, which these don't let happen: whoever sees the flag has the
// answer too. InterlockedExchange alone doesn't promise that.
void SayDone(volatile long *done);
bool IsDone(const volatile long *done);

// Waits until all of them are done - before Omni360 ends, as some write a
// file. False if they weren't within ms.
bool FinishBehind(unsigned long ms);

// Everything still on its way to a drive, before Omni360 ends: the library
// kept for the next start, the queues, the log; and that Silta360, if it was
// just loaded, did no harm (SystemLink.h). Every way out calls it.
void FinishWriting();

#endif
