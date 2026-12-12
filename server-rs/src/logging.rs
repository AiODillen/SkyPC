//! Logging: a minimal `tracing` subscriber writing one line per event (`LEVEL target: message
//! field=value ...`). Events at INFO and above only; spans are ignored. What is logged must
//! hold no addresses, keys or ids (the relay logs counters only).
use std::fmt::Write as _;
use std::sync::{Arc, Mutex, PoisonError};

use tracing::field::{Field, Visit};
use tracing::span::{Attributes, Id, Record};
use tracing::{Event, Level, Metadata, Subscriber};

/// Where lines go.
pub type Sink = Arc<dyn Fn(&str) + Send + Sync>;

/// The subscriber.
pub struct LineLogger {
    sink: Sink,
}

impl LineLogger {
    /// Lines to `sink`.
    #[must_use]
    pub fn new(sink: Sink) -> Self {
        Self { sink }
    }

    /// Lines to standard error.
    #[must_use]
    pub fn stderr() -> Self {
        Self::new(Arc::new(|l: &str| eprintln!("{l}")))
    }

    /// Lines into a shared string (for tests).
    #[must_use]
    pub fn capture() -> (Self, Arc<Mutex<String>>) {
        let buf = Arc::new(Mutex::new(String::new()));
        let b = buf.clone();
        let sink: Sink = Arc::new(move |l: &str| {
            let mut g = b.lock().unwrap_or_else(PoisonError::into_inner);
            g.push_str(l);
            g.push('\n');
        });
        (Self::new(sink), buf)
    }
}

struct Fields(String);

impl Visit for Fields {
    fn record_debug(&mut self, f: &Field, v: &dyn std::fmt::Debug) {
        if f.name() == "message" {
            let _ = write!(self.0, " {v:?}");
        } else {
            let _ = write!(self.0, " {}={v:?}", f.name());
        }
    }
}

impl Subscriber for LineLogger {
    fn enabled(&self, m: &Metadata<'_>) -> bool {
        *m.level() <= Level::INFO
    }

    fn new_span(&self, _: &Attributes<'_>) -> Id {
        Id::from_u64(1)
    }

    fn record(&self, _: &Id, _: &Record<'_>) {}

    fn record_follows_from(&self, _: &Id, _: &Id) {}

    fn event(&self, e: &Event<'_>) {
        let m = e.metadata();
        let mut f = Fields(format!("{} {}:", m.level(), m.target()));
        e.record(&mut f);
        (self.sink)(&f.0);
    }

    fn enter(&self, _: &Id) {}

    fn exit(&self, _: &Id) {}
}

/// Make standard-error logging the process default; false if one was already set.
pub fn init_stderr() -> bool {
    tracing::subscriber::set_global_default(LineLogger::stderr()).is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines_have_level_target_message_and_fields() {
        let (l, buf) = LineLogger::capture();
        tracing::subscriber::with_default(l, || {
            tracing::info!(target: "skypc::t", n = 3, "hello {}", "there");
            tracing::debug!("not shown");
        });
        assert_eq!(buf.lock().unwrap().as_str(), "INFO skypc::t: hello there n=3\n");
    }
}
