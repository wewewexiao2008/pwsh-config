import { Agent, Cursor } from "@cursor/sdk";

// Minimal OpenAI-compatible proxy for Cursor's hosted models.
// Exposes Cursor Agent (via @cursor/sdk) as /v1/chat/completions so it can be
// wired into OmniRoute (or any OpenAI-compatible client) as a regular provider.
//
// Run:
//   $env:CURSOR_API_KEY = "<crsr_...>"
//   bun run scripts/cursor-proxy.ts            # default port 8787
//   $env:PORT=8790; bun run scripts/cursor-proxy.ts
//
// Model string convention (colon-separated params):
//   grok-4.6                       -> default variant (effort=high, fast=true)
//   grok-4.6:xhigh                 -> effort=xhigh, fast=false
//   grok-4.6:xhigh:fast            -> effort=xhigh, fast=true
//   grok-4.6::fast                 -> fast=true, effort default
//   claude-opus-5:xhigh:fast:thinking
//
// Endpoints:
//   GET  /health
//   GET  /v1/models                 -> lists Cursor account models
//   POST /v1/chat/completions       -> OpenAI chat completions (stream + non-stream)

const PORT = Number(process.env.PORT ?? 8787);
const API_KEY = process.env.CURSOR_API_KEY!;

if (!API_KEY) {
  console.error("CURSOR_API_KEY is required (get one at https://cursor.com/dashboard/api)");
  process.exit(1);
}

// Each request gets a fresh agent so model/params and conversation state don't
// leak between callers. Agent creation is cheap; the heavy part is the run.
async function getAgent(modelId: string, params: { id: string; value: string }[]) {
  return Agent.create({
    apiKey: API_KEY,
    model: { id: modelId, params },
    local: { cwd: process.cwd() },
  });
}

const EFFORT_LEVELS = new Set([
  "low", "medium", "high", "xhigh", "max", "none", "minimal", "extra-high",
]);

function parseModel(model: string): { id: string; params: { id: string; value: string }[] } {
  const parts = model.split(":");
  const id = parts[0];
  const params: { id: string; value: string }[] = [];
  for (let i = 1; i < parts.length; i++) {
    const p = parts[i]?.trim().toLowerCase();
    if (!p) continue;
    if (p === "fast") params.push({ id: "fast", value: "true" });
    else if (p === "slow") params.push({ id: "fast", value: "false" });
    else if (EFFORT_LEVELS.has(p)) params.push({ id: "effort", value: p });
    else if (p === "thinking") params.push({ id: "thinking", value: "true" });
    else if (p === "no-thinking") params.push({ id: "thinking", value: "false" });
  }
  return { id, params };
}

function messagesToPrompt(messages: any[]): string {
  return messages
    .map((m) => {
      const role = m.role ?? "user";
      const content = typeof m.content === "string" ? m.content : JSON.stringify(m.content);
      if (role === "system") return `# System\n${content}`;
      if (role === "user") return `# User\n${content}`;
      if (role === "assistant") return `# Assistant\n${content}`;
      return `# ${role}\n${content}`;
    })
    .join("\n\n");
}

function extractDelta(event: any): string {
  if (event.type !== "assistant") return "";
  const content = event.message?.content;
  return Array.isArray(content)
    ? content.map((c: any) => c?.text ?? "").join("")
    : "";
}

const server = Bun.serve({
  port: PORT,
  async fetch(req) {
    const url = new URL(req.url);

    if (url.pathname === "/health" && req.method === "GET") {
      return Response.json({ ok: true, keyPrefix: API_KEY.slice(0, 8) });
    }

    if (url.pathname === "/v1/models" && req.method === "GET") {
      try {
        const models = await Cursor.models.list();
        const data = models.map((m) => ({ id: m.id, object: "model" as const, owned_by: "cursor" }));
        return Response.json({ object: "list", data });
      } catch (e: any) {
        return Response.json({ error: { message: e?.message ?? String(e) } }, { status: 500 });
      }
    }

    if (url.pathname === "/v1/chat/completions" && req.method === "POST") {
      let body: any;
      try { body = await req.json(); }
      catch { return Response.json({ error: { message: "invalid json" } }, { status: 400 }); }

      const { model: modelStr, messages, stream } = body ?? {};
      if (!modelStr || !Array.isArray(messages)) {
        return Response.json({ error: { message: "model and messages required" } }, { status: 400 });
      }

      const { id: modelId, params } = parseModel(modelStr);
      const prompt = messagesToPrompt(messages);

      try {
        const agent = await getAgent(modelId, params);
        const run = await agent.send(prompt);
        const id = `chatcmpl-${Date.now()}`;
        const created = Math.floor(Date.now() / 1000);

        if (stream) {
          const stream_ = new ReadableStream({
            async start(controller) {
              const encoder = new TextEncoder();
              const send = (obj: any) =>
                controller.enqueue(encoder.encode(`data: ${JSON.stringify(obj)}\n\n`));
              try {
                for await (const event of run.stream()) {
                  const delta = extractDelta(event);
                  if (delta) {
                    send({
                      id, object: "chat.completion.chunk", created, model: modelStr,
                      choices: [{ index: 0, delta: { content: delta }, finish_reason: null }],
                    });
                  }
                }
                send({
                  id, object: "chat.completion.chunk", created, model: modelStr,
                  choices: [{ index: 0, delta: {}, finish_reason: "stop" }],
                });
                controller.enqueue(encoder.encode("data: [DONE]\n\n"));
              } catch (e: any) {
                send({ error: { message: e?.message ?? String(e) } });
              } finally {
                controller.close();
              }
            },
          });
          return new Response(stream_, {
            headers: {
              "Content-Type": "text/event-stream",
              "Cache-Control": "no-cache",
              "Connection": "keep-alive",
            },
          });
        } else {
          let text = "";
          for await (const event of run.stream()) text += extractDelta(event);
          return Response.json({
            id, object: "chat.completion", created, model: modelStr,
            choices: [{ index: 0, message: { role: "assistant", content: text }, finish_reason: "stop" }],
          });
        }
      } catch (e: any) {
        return Response.json({ error: { message: e?.message ?? String(e) } }, { status: 500 });
      }
    }

    return Response.json({ error: { message: "not found" } }, { status: 404 });
  },
});

console.log(`cursor-proxy listening on http://127.0.0.1:${server.port}`);
console.log(`  GET  /health`);
console.log(`  GET  /v1/models`);
console.log(`  POST /v1/chat/completions  (model e.g. "grok-4.6:xhigh:fast")`);
