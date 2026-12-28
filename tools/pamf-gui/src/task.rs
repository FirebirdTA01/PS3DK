//! Work beside the window.

use std::sync::mpsc::{self, Receiver, TryRecvError};

/// One piece of work that runs in the background.  A new one takes the place of the
/// old one, whose result is then thrown away.
pub struct Task<T> {
    result: Option<Receiver<T>>,
}

impl<T> Default for Task<T> {
    fn default() -> Self {
        Task { result: None }
    }
}

impl<T: Send + 'static> Task<T> {
    pub fn start(&mut self, work: impl FnOnce() -> T + Send + 'static) {
        let (send, result) = mpsc::channel();
        // Nobody listens any more when other work was started.
        std::thread::spawn(move || drop(send.send(work())));
        self.result = Some(result);
    }

    pub fn forget(&mut self) {
        self.result = None;
    }

    pub fn is_running(&self) -> bool {
        self.result.is_some()
    }

    /// The result, once.  `Some(None)` when the work ended without one.
    pub fn poll(&mut self) -> Option<Option<T>> {
        let result = match self.result.as_ref()?.try_recv() {
            Err(TryRecvError::Empty) => return None,
            Ok(result) => Some(result),
            Err(TryRecvError::Disconnected) => None,
        };
        self.result = None;
        Some(result)
    }
}
