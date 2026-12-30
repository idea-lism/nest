// A client of `nest s`, see specs/server.md
const { spawn } = require("node:child_process");

// onDiagnostics(params): of textDocument/publishDiagnostics
// onExit(reason): it ended, but not by stop()
function startServer(file, { onDiagnostics, onExit }) {
  const child = spawn(file, ["s"]);
  const queue = []; // until it is initialized
  const waiting = new Map(); // id of a request => what to do with its result
  let requestCount = 0;
  let isReady = false;
  let isStopped = false;
  let output = Buffer.alloc(0);
  let errors = "";

  function send(message) {
    const content = Buffer.from(JSON.stringify({ jsonrpc: "2.0", ...message }));
    child.stdin.write(`Content-Length: ${content.length}\r\n\r\n`);
    child.stdin.write(content);
  }

  function sendWhenReady(message) {
    if (isReady) {
      send(message);
    } else {
      queue.push(message);
    }
  }

  function receive(message) {
    if (message.method === "textDocument/publishDiagnostics") {
      onDiagnostics(message.params);
    } else if (message.id === 0) {
      isReady = true;
      send({ method: "initialized", params: {} });
      queue.forEach(send);
    } else if (waiting.has(message.id)) {
      waiting.get(message.id)(message.result);
      waiting.delete(message.id);
    }
  }

  const exited = new Promise((resolve) => {
    function end(reason) {
      if (!isStopped) {
        isStopped = true;
        onExit(reason);
      }
      waiting.forEach((answer) => answer());
      resolve();
    }
    child.on("error", (error) => end(error.message));
    child.on("close", (code, signal) => end(errors.trim() || `it ended with ${signal ?? `exit code ${code}`}`));
  });
  child.stdin.on("error", () => {}); // it ended: "close" tells why
  child.stderr.on("data", (data) => (errors += data));
  child.stdout.on("data", (data) => {
    output = Buffer.concat([output, data]);
    let header;
    while (!isStopped && (header = /^Content-Length: (\d+)\r\n\r\n/.exec(output.toString("latin1", 0, 64)))) {
      const end = header[0].length + Number(header[1]);
      if (output.length < end) {
        break;
      }
      const content = output.toString("utf8", header[0].length, end);
      output = output.subarray(end);
      receive(JSON.parse(content));
    }
  });

  send({ id: 0, method: "initialize", params: { processId: process.pid, rootUri: null, capabilities: {} } });

  return {
    file,
    notify: (method, params) => sendWhenReady({ method, params }),
    // A promise of the result, undefined if there is none: an older nest doesn't know each method.
    request: (method, params) =>
      new Promise((resolve) => {
        const id = ++requestCount;
        waiting.set(id, resolve);
        sendWhenReady({ id, method, params });
      }),
    // It has nothing to save.
    stop() {
      isStopped = true;
      child.kill();
      return exited;
    },
  };
}

module.exports = { startServer };
