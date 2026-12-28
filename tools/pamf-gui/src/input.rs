//! A file that is read beside the window.

use std::path::{Path, PathBuf};
use std::sync::Arc;

use crate::task::Task;

/// One input file.
pub struct Input<T> {
    path: Option<PathBuf>,
    read: Option<Result<Arc<T>, String>>,
    task: Task<Result<T, String>>,
}

impl<T> Default for Input<T> {
    fn default() -> Self {
        Input { path: None, read: None, task: Task::default() }
    }
}

impl<T: Send + Sync + 'static> Input<T> {
    pub(crate) fn choose(&mut self, path: PathBuf, take: impl FnOnce(Vec<u8>) -> Result<T, String> + Send + 'static) {
        self.read = None;
        self.path = Some(path.clone());
        self.task.start(move || take(read_file(&path)?));
    }

    pub(crate) fn clear(&mut self) {
        *self = Input::default();
    }

    /// Whether something new was read.
    pub(crate) fn poll(&mut self) -> bool {
        let Some(result) = self.task.poll() else { return false };
        let result = result.unwrap_or(Err("reading the file has stopped".into()));
        self.read = Some(result.map(Arc::new));
        true
    }

    pub fn path(&self) -> Option<&Path> {
        self.path.as_deref()
    }

    pub fn is_reading(&self) -> bool {
        self.task.is_running()
    }

    /// What was read, when the file is good.
    pub fn ready(&self) -> Option<&Arc<T>> {
        self.read.as_ref()?.as_ref().ok()
    }

    /// Why the file cannot be used.
    pub fn refusal(&self) -> Option<&str> {
        Some(self.read.as_ref()?.as_ref().err()?.as_str())
    }
}

fn read_file(path: &Path) -> Result<Vec<u8>, String> {
    let failed = |e: std::io::Error| format!("cannot read the file: {e}");
    if !std::fs::metadata(path).map_err(failed)?.is_file() {
        return Err("this is not a file".into());
    }
    std::fs::read(path).map_err(failed)
}
