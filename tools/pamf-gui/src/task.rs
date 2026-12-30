//! Work beside the window.

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

/// Work is given a question to ask between its parts: is the result still wanted?
type Work<T> = Box<dyn FnOnce(&dyn Fn() -> bool) -> T + Send>;

/// The newest piece of work, done in the background.
///
/// Work that has begun cannot be stopped, but its result is thrown away when it is
/// no longer wanted, and nothing else begins beside it: at most one piece runs and
/// one, the newest, waits.  So a large file is never worked on many times at once.
pub struct Task<T> {
    shared: Arc<Mutex<Shared<T>>>,
    /// Whether a result is still to come or to be taken.
    wanted: bool,
}

struct Shared<T> {
    /// Whether the thread is there.
    working: bool,
    /// Whether a piece of work has begun and not ended.
    begun: bool,
    next: Option<Work<T>>,
    /// Counts what was started or forgotten: a result belongs to one number.
    number: u64,
    /// `Some(None)` when the work ended without a result.
    result: Option<Option<T>>,
}

impl<T> Default for Task<T> {
    fn default() -> Self {
        let shared = Shared { working: false, begun: false, next: None, number: 0, result: None };
        Task { shared: Arc::new(Mutex::new(shared)), wanted: false }
    }
}

/// No work runs while the lock is held, so what it guards is always whole.
fn lock<T>(shared: &Mutex<Shared<T>>) -> MutexGuard<'_, Shared<T>> {
    shared.lock().unwrap_or_else(PoisonError::into_inner)
}

fn work_on<T>(shared: &Mutex<Shared<T>>) {
    loop {
        let (work, number) = {
            let mut s = lock(shared);
            let Some(work) = s.next.take() else {
                s.working = false;
                return;
            };
            s.begun = true;
            (work, s.number)
        };
        let wanted = || lock(shared).number == number;
        // The work and what it holds are gone when it returns.
        let result = catch_unwind(AssertUnwindSafe(|| work(&wanted))).ok();
        let mut s = lock(shared);
        s.begun = false;
        if s.number == number {
            s.result = Some(result);
        }
    }
}

impl<T> Drop for Task<T> {
    fn drop(&mut self) {
        self.forget();
    }
}

impl<T: Send + 'static> Task<T> {
    /// Do `work` as soon as nothing else runs.  It takes the place of everything
    /// that was started before.
    pub fn start(&mut self, work: impl FnOnce(&dyn Fn() -> bool) -> T + Send + 'static) {
        self.forget();
        self.wanted = true;
        let mut s = lock(&self.shared);
        s.next = Some(Box::new(work));
        if !s.working {
            s.working = true;
            let shared = self.shared.clone();
            std::thread::spawn(move || work_on(&shared));
        }
    }
}

impl<T> Task<T> {
    pub fn forget(&mut self) {
        self.wanted = false;
        let mut s = lock(&self.shared);
        s.number += 1;
        s.next = None;
        s.result = None;
    }

    pub fn is_running(&self) -> bool {
        self.wanted
    }

    /// Whether the newest work has to wait until older work has ended.
    pub fn is_waiting(&self) -> bool {
        let s = lock(&self.shared);
        s.begun && s.next.is_some()
    }

    /// Whether a finished result is waiting to be polled.
    pub fn has_result(&self) -> bool {
        lock(&self.shared).result.is_some()
    }

    /// The result, once.  `Some(None)` when the work ended without one.
    pub fn poll(&mut self) -> Option<Option<T>> {
        let result = lock(&self.shared).result.take()?;
        self.wanted = false;
        Some(result)
    }
}
