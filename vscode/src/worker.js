// Runs a parser outside of the extension's thread. workerData: the output of `nest w`, a JS module
const { parentPort, workerData } = require("node:worker_threads");
const { colorize } = require("./colors.js");

async function load() {
  const { open, exampleHooks } = await import(`data:text/javascript;base64,${Buffer.from(workerData).toString("base64")}`);
  return open({ hooks: exampleHooks });
}

let loading;

parentPort.on("message", async (text) => {
  try {
    loading ??= load();
    const { terms, errors } = (await loading).tokens(text);
    parentPort.postMessage({ tokens: colorize(text, terms), errors });
  } catch (error) {
    parentPort.postMessage({ failure: error.message });
  }
});
