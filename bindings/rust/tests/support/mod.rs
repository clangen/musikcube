use std::{
    process::{Command, Output, Stdio},
    time::{Duration, Instant},
};

/* a native abort must fail one scenario rather than kill the whole harness;
a watchdog also diagnoses teardown waiting forever below Rust's dispatch loop. */
pub fn child_output(command: &mut Command) -> Output {
    let mut child = command.stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().unwrap();
    let deadline = Instant::now() + Duration::from_secs(90);
    let mut timed_out = false;
    while child.try_wait().unwrap().is_none() {
        if Instant::now() >= deadline {
            timed_out = true;
            let _ = child.kill();
            break;
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    let mut output = child.wait_with_output().unwrap();
    if timed_out {
        output.stderr.extend_from_slice(b"\nnative child timed out after 90 seconds\n");
    }
    output
}
