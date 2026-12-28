import type * as controls from "./shared_controls";

async function requestDiagnostic(path: "frame" | "logs", type: string): Promise<Response> {
  const response = await fetch("/espframe/api/v1/diagnostics/" + path, {
    cache: "no-store", signal: AbortSignal.timeout(20000),
  });
  const contentType = response.headers.get("Content-Type")?.split(";")[0];
  if (!response.ok || contentType !== type) {
    const message = !response.ok && contentType === "text/plain" ? await response.text() : "";
    throw new Error(message || "Diagnostics are unavailable. Check the frame and try again.");
  }
  return response;
}

async function captureFrame() {
  const response = await requestDiagnostic("frame", "application/octet-stream");
  const geometry = response.headers.get("X-Frame-Geometry");
  const invalid = "The frame returned an incomplete or invalid image. Try capturing again.";
  if (geometry !== "1280,800" && geometry !== "800,1280") throw new Error(invalid);
  const [width, height] = geometry.split(",").map(Number);
  const pixels = new DataView(await response.arrayBuffer());
  if (pixels.byteLength !== width * height * 2) throw new Error(invalid);

  const canvas = document.createElement("canvas");
  canvas.width = width;
  canvas.height = height;
  const context = canvas.getContext("2d");
  if (!context) throw new Error("This browser could not display the screenshot.");
  const image = context.createImageData(width, height);
  // Firmware sends oriented RGB565 words in the panel's native little-endian order.
  for (let i = 0, j = 0; i < pixels.byteLength; i += 2) {
    const pixel = pixels.getUint16(i, true);
    image.data[j++] = (pixel >> 11) * 255 / 31;
    image.data[j++] = ((pixel >> 5) & 63) * 255 / 63;
    image.data[j++] = (pixel & 31) * 255 / 31;
    image.data[j++] = 255;
  }
  context.putImageData(image, 0, 0);
  return { png: canvas.toDataURL("image/png"), width, height };
}

export function diagnosticTools(el: typeof controls.el, button: typeof controls.button, viewLogs: () => void) {
  const element = el("div");
  const hint = el("p", "field-hint");
  hint.textContent = "Allow anyone with access to frame settings to capture the screen and export logs. This stays on after a restart.";
  const tools = el("div");
  const actions = el("div", "mt-12");
  actions.style.display = "grid";
  actions.style.gridTemplateColumns = "repeat(auto-fit, minmax(155px, 1fr))";
  actions.style.gap = "8px";
  const capture = button("Capture current frame", "btn btn-primary btn-sm");
  const logs = button("Export device logs", "btn btn-secondary btn-sm");
  actions.append(capture, button("View live logs", "btn btn-secondary btn-sm", viewLogs), logs);
  const history = el("p", "field-hint");
  history.textContent = "Export includes up to 64 messages since you enabled Diagnostics or last restarted the frame.";
  const status = el("p", "field-hint");
  status.setAttribute("role", "status");
  const preview = el("figure", "mt-12");
  const image = el("img");
  image.alt = "Captured EspFrame screen";
  image.style.display = "block";
  image.style.width = "100%";
  image.style.maxHeight = "60vh";
  image.style.objectFit = "contain";
  const caption = el("figcaption", "frame-name-row mt-12");
  caption.style.justifyContent = "center";
  const size = el("span", "field-hint");
  const download = el("a", "btn btn-secondary btn-sm");
  download.download = "espframe-screen.png";
  download.textContent = "Download capture";
  download.style.textDecoration = "none";
  caption.append(size, download);
  preview.append(image, caption);
  tools.append(actions, history, status, preview);
  element.append(hint, tools);

  function clearPreview() {
    preview.hidden = true;
    image.removeAttribute("src");
    download.removeAttribute("href");
    size.textContent = "";
  }

  let generation = 0;
  function setEnabled(enabled: boolean) {
    ++generation;
    tools.hidden = !enabled;
    capture.disabled = logs.disabled = false;
    status.textContent = "";
    clearPreview();
  }

  async function run(message: string, action: () => Promise<() => void>) {
    const current = generation;
    capture.disabled = logs.disabled = true;
    status.className = "field-hint";
    status.textContent = message;
    try {
      const show = await action();
      if (current !== generation || !element.isConnected) return;
      show();
      status.textContent = "";
    } catch (error) {
      if (current !== generation) return;
      status.className = "field-error";
      status.textContent = error instanceof Error && !(error instanceof DOMException || error instanceof TypeError)
        ? error.message : "Could not reach the frame. Try again.";
    } finally {
      if (current === generation) capture.disabled = logs.disabled = false;
    }
  }

  capture.onclick = () => run("Capturing the screen…", async () => {
    clearPreview();
    const frame = await captureFrame();
    return () => {
      image.src = download.href = frame.png;
      size.textContent = frame.width + " × " + frame.height + " pixels";
      preview.hidden = false;
    };
  });
  logs.onclick = () => run("Exporting recent logs…", async () => {
    const response = await requestDiagnostic("logs", "text/plain");
    const blob = await response.blob();
    return () => {
      const link = el("a");
      link.download = "espframe-device-logs.txt";
      link.href = URL.createObjectURL(blob);
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 1000);
    };
  });
  return { element, setEnabled };
}
