// Stable content identity lets the device reset its visual cursor for a new message.
export function longMessageRevision(value) {
  let hash = 2166136261;
  for (const character of String(value ?? "")) {
    hash = Math.imul(hash ^ character.codePointAt(0), 16777619) >>> 0;
  }
  return hash || 1;
}
export const MAX_LONG_MESSAGE_BYTES = 2 * 1024 * 1024;
export function moveLongMessageChunk(index, count, action, boundary) {
  const max = Math.max(0, count - 1);
  const current = Math.min(max, Math.max(0, index));
  if (!boundary) return current;
  if (action === "message_page_next") return Math.min(max, current + 1);
  if (action === "message_page_previous") return Math.max(0, current - 1);
  return current;
}

// Bound PC-owned text while preserving Unicode scalar boundaries. This is a
// transport chunker, not a visual line breaker; the device lays out each chunk.
export function splitLongMessage(value, chunkBytes) {
  if (!Number.isInteger(chunkBytes) || chunkBytes < 4) throw new RangeError("chunkBytes must be at least 4");
  const chunks = [];
  let chunk = "", chunkSize = 0, total = 0, truncated = false;
  for (const character of String(value ?? "")) {
    const cp = character.codePointAt(0);
    const bytes = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (total + bytes > MAX_LONG_MESSAGE_BYTES) { truncated = true; break; }
    if (chunkSize + bytes > chunkBytes) {
      chunks.push(chunk);
      chunk = "";
      chunkSize = 0;
    }
    chunk += character;
    chunkSize += bytes;
    total += bytes;
  }
  if (chunk) chunks.push(chunk);
  return { chunks, truncated, totalBytes: total };
}
