// From a grammar to a parser in a worker
const { execFile } = require("node:child_process");
const path = require("node:path");
const { Worker } = require("node:worker_threads");

// The output of `nest w`, a JS module. Rejects with what it says about the grammar.
function compile(nest, grammar, signal) {
  return new Promise((resolve, reject) => {
    const options = { encoding: "buffer", maxBuffer: 1 << 28, signal };
    const child = execFile(nest, ["w", "-", "-o", "-"], options, (error, stdout, stderr) => {
      if (error) {
        const message = stderr.toString().replace(/^stdin:/, "").trim();
        reject(new Error(message || error.message));
      } else {
        resolve(stdout);
      }
    });
    child.stdin.on("error", () => {}); // it ended: the callback tells why
    child.stdin.end(grammar);
  });
}

// parse(text) gives { tokens, errors }: tokens for VS Code, by colors.js, and errors of the module. One text after the other.
// After a failure, or more than `timeLimit` ms, the next text gets a new worker.
function startParser(bytes, timeLimit) {
  let worker;
  let last = Promise.resolve();
  let isStopped = false;

  function run(text) {
    if (isStopped) {
      throw new Error("the parser is stopped");
    }
    if (!worker) {
      worker = new Worker(path.join(__dirname, "worker.js"), { workerData: bytes });
      worker.on("error", () => {}); // while no text waits for it
    }
    const current = worker;
    return new Promise((resolve, reject) => {
      const end = (result) => {
        clearTimeout(timer);
        current.off("message", end).off("error", onError).off("exit", onExit);
        if (result.failure === undefined) {
          resolve(result);
        } else {
          worker = undefined;
          current.terminate();
          reject(new Error(result.failure));
        }
      };
      const onError = (error) => end({ failure: error.message });
      const onExit = () => end({ failure: "the parser is stopped" });
      const onTimeout = () => end({ failure: `the parser needs more than ${timeLimit / 1000} s` });
      const timer = setTimeout(onTimeout, timeLimit);
      current.on("message", end).on("error", onError).on("exit", onExit);
      current.postMessage(text);
    });
  }

  return {
    parse(text) {
      const result = last.then(() => run(text));
      last = result.catch(() => {});
      return result;
    },
    stop() {
      isStopped = true;
      worker?.terminate();
    },
  };
}

module.exports = { compile, startParser };
