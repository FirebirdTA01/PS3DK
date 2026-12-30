//! Work in the background, held and let go by the tests.

use std::sync::mpsc::{channel, Receiver, RecvTimeoutError, Sender};
use std::time::{Duration, Instant};

use pamf_gui::task::Task;

/// Only to end a test that has gone wrong.
const LONG: Duration = Duration::from_secs(20);

type Log = Sender<String>;

/// The result of held work.  As long as it exists, the log stays open.
struct Done {
    name: char,
    _log: Log,
}

/// Work that waits until it is let go, and writes down when it begins and ends.
fn held(name: char, log: &Log) -> (Sender<()>, impl FnOnce(&dyn Fn() -> bool) -> Done + Send + 'static) {
    let (release, wait): (_, Receiver<()>) = channel();
    let log = log.clone();
    let work = move |wanted: &dyn Fn() -> bool| {
        log.send(format!("{name} begins")).unwrap();
        let _ = wait.recv_timeout(LONG);
        log.send(format!("{name} ends, wanted: {}", wanted())).unwrap();
        Done { name, _log: log }
    };
    (release, work)
}

/// Everything that is written until no work and no result exists any more.
fn rest(log: Log, lines: &Receiver<String>) -> Vec<String> {
    drop(log);
    let mut all = Vec::new();
    loop {
        match lines.recv_timeout(LONG) {
            Ok(line) => all.push(line),
            Err(RecvTimeoutError::Disconnected) => return all,
            Err(RecvTimeoutError::Timeout) => panic!("something is still held, after {all:?}"),
        }
    }
}

fn result<T: Send + 'static>(task: &mut Task<T>) -> Option<T> {
    let start = Instant::now();
    loop {
        if let Some(result) = task.poll() {
            assert!(!task.is_running() && task.poll().is_none(), "only once");
            return result;
        }
        assert!(task.is_running() && start.elapsed() < LONG);
        std::thread::sleep(Duration::from_millis(1));
    }
}

#[test]
fn one_runs_and_only_the_newest_waits() {
    for forget in [false, true] {
        let mut task = Task::default();
        let (log, lines) = channel();
        let (a, work) = held('a', &log);
        task.start(work);
        assert_eq!(lines.recv_timeout(LONG).unwrap(), "a begins");
        assert!(!task.is_waiting());
        let (b, work) = held('b', &log);
        task.start(work);
        // If b should ever begin, it does not wait.
        drop(b);
        if forget {
            task.forget();
            assert!(!task.is_running() && !task.is_waiting());
        }
        let (c, work) = held('c', &log);
        task.start(work);
        assert!(task.is_waiting() && task.poll().is_none());
        a.send(()).unwrap();
        assert_eq!(lines.recv_timeout(LONG).unwrap(), "a ends, wanted: false");
        assert_eq!(lines.recv_timeout(LONG).unwrap(), "c begins");
        assert!(task.is_running() && task.poll().is_none(), "the result of a is not shown");
        c.send(()).unwrap();
        assert_eq!(result(&mut task).unwrap().name, 'c');
        assert_eq!(rest(log, &lines), ["c ends, wanted: true"], "b never begins");
    }
}

#[test]
fn forgotten_work_never_begins_or_gives_a_result() {
    for drop_it in [false, true] {
        let mut task = Task::default();
        let (log, lines) = channel();
        let (a, work) = held('a', &log);
        task.start(work);
        assert_eq!(lines.recv_timeout(LONG).unwrap(), "a begins");
        let (b, work) = held('b', &log);
        task.start(work);
        drop(b);
        let kept = if drop_it {
            drop(task);
            None
        } else {
            task.forget();
            Some(task)
        };
        a.send(()).unwrap();
        // The log is closed when the result of a is thrown away.
        assert_eq!(rest(log, &lines), ["a ends, wanted: false"]);
        if let Some(mut task) = kept {
            assert!(task.poll().is_none() && !task.is_running());
            let (log, lines) = channel();
            let (d, work) = held('d', &log);
            task.start(work);
            d.send(()).unwrap();
            assert_eq!(result(&mut task).unwrap().name, 'd');
            assert_eq!(rest(log, &lines), ["d begins", "d ends, wanted: true"]);
        }
    }
}

#[test]
fn work_that_panics_ends_without_a_result() {
    let mut task = Task::default();
    task.start(|_| -> u8 { panic!("on purpose") });
    assert_eq!(result(&mut task), None);
    task.start(|_| 7);
    assert_eq!(result(&mut task), Some(7));
}
