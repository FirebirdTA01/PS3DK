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
    pub(crate) fn choose(&mut self, path: PathBuf, take: impl FnOnce(Vec<u8>, &dyn Fn() -> bool) -> Result<T, String> + Send + 'static) {
        self.read = None;
        self.path = Some(path.clone());
        self.task.start(move |wanted| read(&path, wanted, take));
    }

    pub(crate) fn clear(&mut self) {
        // The task stays: what it has begun still counts as the one that runs.
        self.task.forget();
        self.path = None;
        self.read = None;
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

    /// Whether `output` is this file, also under another path or, where the system
    /// does not tell them apart, in other letters.  It must not be written then.
    pub fn is_at(&self, output: &Path) -> bool {
        // A file that is not there yet is no input.
        let same = |input: &Path| Some(input.canonicalize().ok()? == output.canonicalize().ok()?);
        self.path().and_then(same).unwrap_or(false)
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

/// Asked between the parts of long work.  The text is never shown: nobody waits for
/// this result any more.
pub(crate) fn still(wanted: &dyn Fn() -> bool) -> Result<(), String> {
    if wanted() {
        Ok(())
    } else {
        Err("no longer wanted".into())
    }
}

fn read<T>(path: &Path, wanted: &dyn Fn() -> bool, take: impl FnOnce(Vec<u8>, &dyn Fn() -> bool) -> Result<T, String>) -> Result<T, String> {
    let data = read_file(path)?;
    still(wanted)?;
    take(data, wanted)
}

fn read_file(path: &Path) -> Result<Vec<u8>, String> {
    let failed = |e: std::io::Error| format!("cannot read the file: {e}");
    if !std::fs::metadata(path).map_err(failed)?.is_file() {
        return Err("this is not a file".into());
    }
    pamftool::read_file(path).map_err(failed)
}

#[cfg(test)]
mod tests {
    use std::sync::mpsc::channel;
    use std::time::Duration;

    use super::*;

    const LONG: Duration = Duration::from_secs(20);

    /// A file that is there, also on another system than the one that built the tests.
    fn file() -> PathBuf {
        std::env::current_exe().unwrap()
    }

    #[test]
    fn a_file_chosen_after_clear_waits_for_the_one_before() {
        let (begun, begins) = channel();
        let (release, wait) = channel::<()>();
        let mut input = Input::<u8>::default();
        let first = begun.clone();
        input.choose(file(), move |_, _| {
            first.send(1).unwrap();
            wait.recv_timeout(LONG).unwrap();
            Ok(1)
        });
        assert_eq!(begins.recv_timeout(LONG), Ok(1));
        input.clear();
        assert!(input.path().is_none() && !input.is_reading() && input.ready().is_none());
        input.choose(file(), move |_, _| {
            begun.send(2).unwrap();
            Ok(2)
        });
        assert!(input.task.is_waiting(), "the first one still runs");
        release.send(()).unwrap();
        assert_eq!(begins.recv_timeout(LONG), Ok(2));
        while !input.poll() {
            std::thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(input.ready().map(|n| **n), Some(2));
    }

    #[test]
    fn a_file_that_is_not_wanted_any_more_is_not_looked_at() {
        assert_eq!(read(&file(), &|| true, |data, _| Ok(data.len() > 9)), Ok(true));
        assert!(read(&file(), &|| false, |_, _| -> Result<(), String> { panic!("looked at") }).is_err());
    }
}
