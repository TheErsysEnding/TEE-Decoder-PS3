// ppu_floats.mjs - leaf 2.2 G6's listing check: in ppu-gcc's assembly (-S) of a source, every floating-point load and
// store (lfs / lfd / stfs / stfd and their update and indexed forms, stfiwx) must use an address that is provably
// word-aligned (a multiple of 4): the PPU stops the thread on a floating-point access to an address that is not (an
// alignment interrupt; the console's lesson in dmx_mkv.c's ebml_float and dmx_int.h's dmx_f32_bits / dmx_f64_bits /
// dmx_i2d).
//   node ppu_floats.mjs FILE.s [FUNCTION_REGEX]    (only the functions whose names match; default: all)
// How: for every general register the check knows a lower bound of its value's trailing zero bits (2: a multiple of
// 4), followed through each function's control flow to the fixpoint (over its basic blocks; where paths join, the
// smaller bound):
//   r1 (the stack pointer) is 16-byte aligned at every instruction (the ABI), r2 (the TOC) 8;
//   li / lis: the constant's; ld rD,.LCn@toc(2): the address the TOC entry holds - its symbol's alignment from the
//     listing (.align / .p2align and the bytes emitted since, .comm / .lcomm), none for a symbol defined elsewhere;
//     addis rD,r2,sym@toc@ha then sym@toc@l on it: the symbol's;
//   add / subf / addi / addis / or / xor: the smaller of the operands'; and / andi. / andc: the larger (andc: rA's);
//     multiplications add them; shifts left, clrrdi / clrrwi and the rotate-and-mask forms that clear low bits add or
//     set zeros; shifts right take them away; extsw / extsh / extsb / clrldi / clrlwi keep them; isel: the smaller;
//   anything else that writes a register (a load from memory, a call's result, an argument at entry): 0;
//   stack slots: a 64-bit store of a register to d(r1) keeps its bound for a reload from that slot; a narrower store
//     over the slot, a new frame (r1 written), any call (the callee may write the caller's frame header, its
//     parameter save area and below r1), a store through a register that may point into the stack (or any store
//     once a stack address reached memory or a callee), and any vector store, string store or dcbz forget them;
//   a call (any branch with link, a conditional one too) makes r0 and r3 - r12 unknown; r14 - r31 keep their bounds.
// An access's address: D-form disp(rA): the smaller of rA's bound and the displacement's (a numeric one; sym@toc@l
// on the register its @toc@ha set, or sym@toc on r2: the symbol's alignment); X-form (rA|0) + rB: the smaller of the
// two (rA = 0: rB's). Under 2: the access is flagged. A block that no branch in the listing reaches, and a label that
// the function's data names (a jump table's case: .long .Lcase-.Ltable), are entered from where the check cannot
// see: nothing known there but r1 and r2. Every floating-point access of the listing must lie in a function found.
// Prints one line per flagged access ("FILE: FUNCTION: line N: INSN (address aligned to 2^k at most)") and
// "PPU FLOATS OK n accesses (l loads, s stores) in m functions" or "PPU FLOATS BAD k of n accesses"; exit 1 on a
// flagged access, 2 on a usage error or when a function asked for is not in the listing.
import { readFileSync } from 'node:fs';

const [file, only] = process.argv.slice(2);
if (!file) {
  console.log('usage: node ppu_floats.mjs FILE.s [FUNCTION_REGEX]');
  process.exit(2);
}
const want = only ? new RegExp(only) : null;
const text = readFileSync(file, 'utf8').split('\n').map((l) => l.replace(/#.*$/, ''));

const MAXTZ = 64;
// trailing zero bits of a number (BigInt-safe for 64-bit constants); 0 -> 64
function tzNum(s) {
  let v;
  try { v = BigInt.asUintN(64, BigInt(s)); } catch { return 0; }
  if (v === 0n) return MAXTZ;
  let n = 0;
  while (!(v & 1n)) { v >>= 1n; n++; }
  return n;
}
const isNum = (s) => /^-?(0x[0-9a-fA-F]+|\d+)$/.test(s || '');
const gprOf = (s) => (/^\d+$/.test(s || '') && Number(s) < 32 ? Number(s) : -1);

// ---- the data: symbols' alignment, the TOC's entries ----------------------------------------------------------------
const align = new Map();    // symbol -> trailing zero bits of its address
const tocEntry = new Map(); // .LCn (in .toc) -> { sym, off }
const alias = new Map();    // .set NAME,OTHER (GCC merges equal TOC entries)
{
  let sect = '.text', base = -1, off = 0, pendingToc = null;   // base: the last .align's bits (-1: none); off: bytes since
  const emit = (n) => { off = off < 0 || n < 0 ? -1 : off + n; };
  const known = () => (base < 0 || off < 0 ? 0 : Math.min(base, tzNum(String(off))));
  for (const line of text) {
    const s = line.trim();
    if (!s) continue;
    let m;
    if ((m = /^\.section\s+("?)([^",\s]+)\1/.exec(s))) { sect = m[2]; base = -1; off = 0; continue; }
    if (/^\.(text|data|bss)\b/.test(s)) { sect = s.slice(0, 5).replace(/\s.*$/, ''); base = -1; off = 0; continue; }
    if (s === '.previous') { base = -1; off = 0; continue; }
    if ((m = /^\.(p2align|align)\s+(\d+)/.exec(s))) {
      // (two in a row: the larger; after bytes were emitted: this one)
      base = Math.min(MAXTZ, off === 0 ? Math.max(base, Number(m[2])) : Number(m[2]));
      off = 0;
      continue;
    }
    if ((m = /^\.set\s+([.\w$]+)\s*,\s*([.\w$]+)\s*$/.exec(s))) { alias.set(m[1], m[2]); continue; }
    if ((m = /^\.(l?comm)\s+([^,\s]+)\s*,\s*([^,\s]+)\s*(?:,\s*(\d+))?/.exec(s))) {
      align.set(m[2], m[4] ? tzNum(m[4]) : 0);
      continue;
    }
    if ((m = /^([.\w$]+):$/.exec(s))) {
      // (the TOC: a table of doublewords - every entry 8-byte aligned)
      if (sect === '.toc') { align.set(m[1], 3); pendingToc = m[1]; continue; }
      if (!/^\.?text/.test(sect)) align.set(m[1], known());
      continue;
    }
    if ((m = /^\.(quad|8byte|tc)\s+(.*)$/.exec(s))) {
      if (pendingToc && sect === '.toc') {
        const v = m[1] === 'tc' ? m[2].split(',').slice(1).join(',').trim() : m[2].trim();
        const t = /^([.\w$]+)\s*(?:([+-])\s*(\d+))?$/.exec(v);
        tocEntry.set(pendingToc, t ? { sym: t[1], off: t[3] ? Number(t[2] + t[3]) : 0 } : { sym: null, off: 0 });
      }
      pendingToc = null;
      emit(8 * (m[1] === 'tc' ? 1 : m[2].split(',').length));
      continue;
    }
    pendingToc = null;
    if ((m = /^\.(long|4byte|int|word)\s+(.*)$/.exec(s))) { emit(4 * m[2].split(',').length); continue; }
    if ((m = /^\.(short|2byte|half|hword)\s+(.*)$/.exec(s))) { emit(2 * m[2].split(',').length); continue; }
    if ((m = /^\.byte\s+(.*)$/.exec(s))) { emit(m[1].split(',').length); continue; }
    if ((m = /^\.(zero|space|skip)\s+(\d+)/.exec(s))) { emit(Number(m[2])); continue; }
    if (/^\.(string|asciz|ascii)\b/.test(s)) { emit(-1); continue; }
  }
}
// a name through its .set aliases
function real(name) {
  for (let k = 0; k < 16 && alias.has(name); k++) name = alias.get(name);
  return name;
}
// a symbol's alignment bits (null: not defined in the listing)
function symAlign(name) {
  const r = real(name);
  return align.has(r) ? align.get(r) : null;
}
// the address a TOC entry holds: its alignment bits (the symbol's, with the offset), 0 when not known
function tocAlign(lc) {
  const e = tocEntry.get(real(lc));
  if (!e || !e.sym) return 0;
  const a = symAlign(e.sym);
  return a === null ? 0 : Math.min(a, tzNum(String(e.off)));
}
// "disp(rN)" -> { disp, base }
function mem(a) {
  const m = /^(.*)\((\d+)\)$/.exec(a || '');
  return m ? { disp: m[1].trim(), base: Number(m[2]) } : null;
}

// ---- functions: the code from ".L.name:" (ELFv1: the code entry behind the .opd descriptor) to its .size ----------
const funcs = [];
{
  let cur = null;
  text.forEach((line, i) => {
    const m = /^\.L\.([A-Za-z_][\w.$]*):\s*$/.exec(line);
    if (m) {
      cur = { name: m[1], lines: [] };
      funcs.push(cur);
      return;
    }
    if (cur && /^\s*\.size\s/.test(line) && line.includes(cur.name)) { cur = null; return; }
    if (cur) cur.lines.push({ n: i + 1, raw: line });
  });
}

const FMEM = /^(lfs|lfd|stfs|stfd)(u?)(x?)$|^stfiwx$/;
const FPLINE = /^\s+(lfs|lfd|stfs|stfd)u?x?\s|^\s+stfiwx\s/;
// branches: b[cond][lr|ctr][l][a] - cond: lt le eq ge gt nl ne ng so ns un nu, dnz / dz and their t / f forms, t, f,
// or c (bc's BO, BI form; taken as conditional); with l: a call (a conditional one too); with lr / ctr: a return or
// an indirect jump (a conditional one goes on to the next instruction as well); else a jump to the last operand's
// label. The static prediction hints (+ / -) are dropped before.
const BR = /^b(lt|le|eq|ge|gt|nl|ne|ng|so|ns|un|nu|dnzt|dnzf|dzt|dzf|dnz|dz|t|f|c)?(lr|ctr)?(l)?(a)?$/;
function branch(op) {
  const m = BR.exec(op);
  return m ? { cond: !!m[1], reg: !!m[2], link: !!m[3] } : null;
}
const isCall = (op) => { const b = branch(op); return !!(b && b.link); };
// instructions whose first operand is not a general register they write (FP / vector registers, condition fields,
// stores, compares, branches, traps, cache and sync instructions)
const NOGPR = /^(st|cmp|b|tw|td|mt|dcb|icb|sync|isync|lwsync|ptesync|eieio|nop|f|lf|v|lv|cr|mcrf|dss|dst|mffs|mfvscr|\.)/;

function parse(line) {
  const s = line.trim();
  if (!s) return null;
  const lab = /^([.\w$]+):$/.exec(s);
  if (lab) return { label: lab[1] };
  if (s.startsWith('.')) return null;
  const sp = s.search(/\s/);
  const op = (sp < 0 ? s : s.slice(0, sp)).replace(/[+-]$/, '');
  const args = sp < 0 ? [] : s.slice(sp).trim().split(',').map((x) => x.trim());
  return { op, args };
}

function analyse(fn) {
  const insns = [];
  for (const l of fn.lines) {
    const p = parse(l.raw);
    if (p) insns.push({ ...p, n: l.n, raw: l.raw.trim() });
  }
  // basic blocks
  const isBranch = (op) => { const b = branch(op); return !!(b && !b.link); };
  const blocks = [];
  let b = { insns: [], labels: [] };
  const flush = () => { if (b.insns.length || b.labels.length) blocks.push(b); b = { insns: [], labels: [] }; };
  for (const x of insns) {
    if (x.label) {
      if (b.insns.length) flush();
      b.labels.push(x.label);
      continue;
    }
    b.insns.push(x);
    if (isBranch(x.op)) flush();
  }
  flush();
  const at = new Map();
  blocks.forEach((bl, i) => bl.labels.forEach((l) => at.set(l, i)));
  blocks.forEach((bl, i) => {
    const last = bl.insns[bl.insns.length - 1];
    bl.succ = [];
    if (!last || !isBranch(last.op)) {
      if (i + 1 < blocks.length) bl.succ.push(i + 1);
      return;
    }
    const br = branch(last.op);
    const target = last.args[last.args.length - 1];
    const known = target !== undefined && at.has(target) ? at.get(target) : -1;
    if (br.reg) {                                            // a return / an indirect jump (jump tables: below)
      if (br.cond && i + 1 < blocks.length) bl.succ.push(i + 1);
      return;
    }
    if (!br.cond) { if (known >= 0) bl.succ.push(known); return; }   // (a label outside the function: a tail call)
    if (known >= 0) bl.succ.push(known);                    // a conditional branch (or bdnz): target and fall-through
    if (i + 1 < blocks.length) bl.succ.push(i + 1);
  });
  const preds = blocks.map(() => []);
  blocks.forEach((bl, i) => bl.succ.forEach((s) => preds[s].push(i)));

  // the state: tz (trailing zero bound), stk (may point into the stack frame), ha (the symbol of an @toc@ha), slots,
  // esc (a stack address may have reached memory or a callee). start(true): the function's entry; start(false): a
  // block reached from where the check cannot see (a jump table's target) - nothing known but r1 and r2
  const start = (entry) => {
    const st = { tz: Array(32).fill(0), stk: Array(32).fill(false), ha: Array(32).fill(null), slot: new Map(), esc: !entry };
    st.tz[1] = 4; st.stk[1] = true; st.tz[2] = 3;
    if (!entry) st.stk.fill(true);
    return st;
  };
  const copy = (s) => ({ tz: s.tz.slice(), stk: s.stk.slice(), ha: s.ha.slice(), slot: new Map(s.slot), esc: s.esc });
  const join = (a, c) => {
    if (!a) return copy(c);
    const r = copy(a);
    for (let i = 0; i < 32; i++) {
      r.tz[i] = Math.min(a.tz[i], c.tz[i]);
      r.stk[i] = a.stk[i] || c.stk[i];
      r.ha[i] = a.ha[i] === c.ha[i] ? a.ha[i] : null;
    }
    r.slot = new Map();
    for (const [k, v] of a.slot) {
      const w = c.slot.get(k);
      if (w) r.slot.set(k, { tz: Math.min(v.tz, w.tz), stk: v.stk || w.stk });
    }
    r.esc = a.esc || c.esc;
    return r;
  };
  const same = (a, c) => a && c && a.esc === c.esc && a.tz.every((v, i) => v === c.tz[i] && a.stk[i] === c.stk[i] && a.ha[i] === c.ha[i]) &&
    a.slot.size === c.slot.size && [...a.slot].every(([k, v]) => { const w = c.slot.get(k); return w && w.tz === v.tz && w.stk === v.stk; });

  // a register's bound / stack flag (r0 as a base or rA of addi / isel: the number 0)
  const T = (st, r) => (r === 1 ? 4 : r === 2 ? 3 : r >= 0 ? st.tz[r] : 0);
  const S = (st, r) => (r >= 0 ? st.stk[r] : false);
  const set = (st, d, tz, stk = false, ha = null) => {
    if (d === 1) { st.slot.clear(); return; }          // (r1 stays 16-byte aligned; its slots move)
    if (d === 2 || d < 0) return;                       // (r2: the TOC pointer, restored after calls)
    st.tz[d] = Math.max(0, Math.min(MAXTZ, tz));
    st.stk[d] = stk;
    st.ha[d] = ha;
  };
  const forgetSlots = (st) => st.slot.clear();
  // the displacement of a D-form access on base rA: its bound (null: not one we know)
  const dispTz = (st, disp, base) => {
    if (isNum(disp)) return tzNum(disp);
    let m;
    if ((m = /^([.\w$]+)@toc@l$/.exec(disp)) && base >= 0 && st.ha[base] === m[1]) return symAlign(m[1]) ?? 0;
    return null;
  };

  // one instruction; returns { access, tz } for a floating-point access
  function step(st, x) {
    const { op, args } = x;
    let m;
    if ((m = FMEM.exec(op))) {
      const indexed = op === 'stfiwx' || m[3] === 'x', update = m[2] === 'u';
      let tz, base;
      if (indexed) {
        const ra = gprOf(args[1]), rb = gprOf(args[2]);
        tz = ra === 0 ? T(st, rb) : Math.min(T(st, ra), T(st, rb));
        base = ra;
        if (update && ra > 0) set(st, ra, tz, S(st, ra) || S(st, rb));
      } else {
        const a = mem(args[1]);
        if (!a) return { access: true, tz: 0 };
        let dt;
        if ((m = /^([.\w$]+)@toc$/.exec(a.disp)) && a.base === 2) dt = symAlign(m[1]) ?? 0;
        else dt = dispTz(st, a.disp, a.base);
        if (dt === null) tz = 0;
        else if (/@toc@l$/.test(a.disp) || /@toc$/.test(a.disp)) tz = dt;          // (the symbol's own address)
        else tz = a.base === 0 ? dt : Math.min(T(st, a.base), dt);
        base = a.base;
        if (update && a.base > 0) set(st, a.base, tz, S(st, a.base));
      }
      // a floating-point store into a stack slot: that slot no longer holds a register's value
      if (/^st/.test(op)) {
        if (indexed) {
          const ra = gprOf(args[1]), rb = gprOf(args[2]);
          if (ra === 1 || rb === 1 || S(st, ra) || S(st, rb) || st.esc) forgetSlots(st);
        } else if (base === 1) {
          killSlot(st, mem(args[1]).disp, op === 'stfd' || op === 'stfdu' ? 8 : 4);
        } else if (S(st, base) || st.esc) {
          forgetSlots(st);
        }
      }
      return { access: true, tz };
    }
    if (isCall(op)) {
      let stackArg = false;
      for (let i = 3; i <= 10; i++) stackArg = stackArg || st.stk[i];
      if (stackArg) st.esc = true;
      // (the callee may write the caller's frame header and parameter save area - and the stack below r1 - and,
      // once a stack address got out, anything: every slot is forgotten)
      forgetSlots(st);
      set(st, 0, 0);
      for (let i = 3; i <= 12; i++) set(st, i, 0);
      return null;
    }
    // general stores: stack slots; a stored stack address escapes
    if (/^st[bhwd]/.test(op) || /^stq/.test(op) || /^stmw/.test(op) || /^stswi/.test(op)) {
      const rs = gprOf(args[0]);
      if (S(st, rs)) st.esc = true;
      const indexed = /x$/.test(op);
      if (!indexed) {
        const a = mem(args[1]);
        if (a && a.base === 1 && isNum(a.disp)) {
          const size = /^std/.test(op) ? 8 : /^stw/.test(op) ? 4 : /^sth/.test(op) ? 2 : /^stb/.test(op) ? 1 : 1 << 10;
          if (/u$/.test(op)) { forgetSlots(st); return null; }            // (a new frame: r1 moves)
          killSlot(st, a.disp, size);
          if (op === 'std') st.slot.set(String(Number(a.disp)), { tz: T(st, rs), stk: S(st, rs) });
        } else if (!a || S(st, a.base) || st.esc) {
          forgetSlots(st);
        }
        if (a && /u$/.test(op) && a.base !== 1) set(st, a.base, Math.min(T(st, a.base), isNum(a.disp) ? tzNum(a.disp) : 0), S(st, a.base));
      } else {
        const ra = gprOf(args[1]), rb = gprOf(args[2]);
        if (ra === 1 || rb === 1 || S(st, ra) || S(st, rb) || st.esc) forgetSlots(st);
        if (/ux$/.test(op) && ra > 0) set(st, ra, Math.min(T(st, ra), T(st, rb)), S(st, ra) || S(st, rb));
      }
      return null;
    }
    if (/^lmw$/.test(op)) {
      for (let r = gprOf(args[0]); r >= 0 && r < 32; r++) set(st, r, 0);
      return null;
    }
    if (/^st/.test(op) || /^dcbz/.test(op)) {
      // (any other store - vector stores, stswx - and dcbz, which zeroes a cache block: the slots may be hit)
      forgetSlots(st);
      return null;
    }
    if (op.startsWith('mffs') || op === 'mfvscr' || NOGPR.test(op)) {
      // (update forms of floating-point loads were handled above; vector loads have none)
      return null;
    }
    const d = gprOf(args[0]);
    if (d < 0) return null;
    const a1 = gprOf(args[1]), a2 = gprOf(args[2]);
    const n2 = args[2], n3 = Number(args[3]), n4 = Number(args[4]);
    const anyStk = args.slice(1).some((a) => S(st, gprOf(a)));
    const opb = op.replace(/\.$/, '');
    // GPR loads (and their update forms)
    if (/^l(bz|hz|ha|wz|wa|d|hbr|wbr|dbr|bzu|hzu|hau|wzu|du|warx|darx)x?$/.test(opb) || /^l(bz|hz|ha|wz|wa|d)ux$/.test(opb)) {
      let tz = 0, stk = false;
      if (opb === 'ld') {
        const a = mem(args[1]);
        let mm;
        if (a && a.base === 2 && (mm = /^([.\w$]+)@toc$/.exec(a.disp))) tz = tocAlign(mm[1]);
        else if (a && (mm = /^([.\w$]+)@toc@l$/.exec(a.disp)) && st.ha[a.base] === mm[1]) tz = tocAlign(mm[1]);
        else if (a && a.base === 1 && isNum(a.disp)) {
          const v = st.slot.get(String(Number(a.disp)));
          if (v) { tz = v.tz; stk = v.stk; }
        }
      }
      if (/u$/.test(opb) || /ux$/.test(opb)) {
        if (/x$/.test(opb)) { const ra = gprOf(args[1]), rb = gprOf(args[2]); if (ra > 0 && ra !== d) set(st, ra, Math.min(T(st, ra), T(st, rb)), S(st, ra) || S(st, rb)); }
        else { const a = mem(args[1]); if (a && a.base > 0 && a.base !== d) set(st, a.base, Math.min(T(st, a.base), isNum(a.disp) ? tzNum(a.disp) : 0), S(st, a.base)); }
      }
      set(st, d, tz, stk);
      return null;
    }
    switch (opb) {
      case 'li': set(st, d, isNum(args[1]) ? tzNum(args[1]) : 0); return null;
      case 'lis': set(st, d, isNum(args[1]) ? Math.min(MAXTZ, tzNum(args[1]) + 16) : 0); return null;
      case 'la': {
        const a = mem(args[1]);
        const dt = a ? dispTz(st, a.disp, a.base) : null;
        if (!a || dt === null) set(st, d, 0, a ? S(st, a.base) : false);
        else if (/@toc@l$/.test(a.disp)) set(st, d, dt);
        else set(st, d, a.base === 0 ? dt : Math.min(T(st, a.base), dt), S(st, a.base));
        return null;
      }
      case 'addi': case 'addic': case 'subfic': {
        if (a1 === 0 && opb === 'addi') { set(st, d, isNum(n2) ? tzNum(n2) : 0); return null; }
        const dt = dispTz(st, n2, a1);
        if (dt === null) set(st, d, 0, S(st, a1));
        else if (/@toc@l$/.test(n2)) set(st, d, dt);
        else set(st, d, Math.min(T(st, a1), dt), S(st, a1));
        return null;
      }
      case 'addis': {
        let mm;
        if (a1 === 2 && (mm = /^([.\w$]+)@toc@ha$/.exec(n2))) { set(st, d, 0, false, mm[1]); return null; }
        if (a1 === 0) { set(st, d, isNum(n2) ? Math.min(MAXTZ, tzNum(n2) + 16) : 0); return null; }
        set(st, d, isNum(n2) ? Math.min(T(st, a1), tzNum(n2) + 16) : 0, S(st, a1));
        return null;
      }
      case 'add': case 'addc': case 'subf': case 'subfc': case 'xor':
        set(st, d, Math.min(T(st, a1), T(st, a2)), anyStk); return null;
      case 'or':
        if (a1 === a2) { set(st, d, T(st, a1), S(st, a1), st.ha[a1]); return null; }
        set(st, d, Math.min(T(st, a1), T(st, a2)), anyStk); return null;
      case 'mr': set(st, d, T(st, a1), S(st, a1), a1 >= 0 ? st.ha[a1] : null); return null;
      case 'ori': case 'xori': set(st, d, Math.min(T(st, a1), isNum(n2) ? tzNum(n2) : 0), anyStk); return null;
      case 'oris': case 'xoris': set(st, d, Math.min(T(st, a1), isNum(n2) ? tzNum(n2) + 16 : 0), anyStk); return null;
      case 'and': set(st, d, Math.max(T(st, a1), T(st, a2)), anyStk); return null;
      case 'andc': set(st, d, T(st, a1), anyStk); return null;
      case 'andi': set(st, d, Math.max(T(st, a1), isNum(n2) ? tzNum(n2) : 0), anyStk); return null;
      case 'andis': set(st, d, Math.max(T(st, a1), isNum(n2) ? tzNum(n2) + 16 : 0), anyStk); return null;
      case 'neg': case 'extsw': case 'extsh': case 'extsb': case 'clrldi': case 'clrlwi':
        set(st, d, T(st, a1), anyStk); return null;
      case 'mulli': set(st, d, T(st, a1) + (isNum(n2) ? tzNum(n2) : 0), anyStk); return null;
      case 'mullw': case 'mulld': set(st, d, T(st, a1) + T(st, a2), anyStk); return null;
      case 'slwi': case 'sldi': set(st, d, T(st, a1) + (isNum(n2) ? Number(n2) : 0), anyStk); return null;
      case 'slw': case 'sld': set(st, d, T(st, a1), anyStk); return null;
      case 'srwi': case 'srdi': case 'srawi': case 'sradi':
        set(st, d, isNum(n2) ? T(st, a1) - Number(n2) : 0, anyStk); return null;
      case 'clrrwi': case 'clrrdi': set(st, d, Math.max(isNum(n2) ? Number(n2) : 0, T(st, a1)), anyStk); return null;
      case 'rlwinm': {
        const sh = Number(n2), mb = n3, me = n4;
        const low = mb <= me ? 31 - me : 0;
        const kept = sh === 0 ? T(st, a1) : mb <= me && me === 31 - sh ? T(st, a1) + sh : 0;
        set(st, d, Math.max(low, kept), anyStk);
        return null;
      }
      case 'rldicl': {
        const sh = Number(n2), mb = n3;
        set(st, d, sh === 0 ? T(st, a1) : mb === 64 - sh ? T(st, a1) - mb : 0, anyStk);
        return null;
      }
      case 'rldicr': {
        const sh = Number(n2), me = n3;
        const kept = sh === 0 ? T(st, a1) : me === 63 - sh ? T(st, a1) + sh : 0;
        set(st, d, Math.max(63 - me, kept), anyStk);
        return null;
      }
      case 'rldic': set(st, d, T(st, a1) + Number(n2), anyStk); return null;
      case 'isel': set(st, d, a1 === 0 ? T(st, a2) : Math.min(T(st, a1), T(st, a2)), anyStk); return null;
      default:
        set(st, d, 0, anyStk);                         // (anything else: nothing known, a stack address may pass)
        return null;
    }
  }
  function killSlot(st, disp, size) {
    if (!isNum(disp)) { forgetSlots(st); return; }
    const lo = Number(disp), hi = lo + size;
    for (const k of [...st.slot.keys()]) {
      const s = Number(k);
      if (s < hi && lo < s + 8) st.slot.delete(k);
    }
  }

  // to the fixpoint. Blocks that no branch reaches, and labels that the function's data name (a jump table's entries:
  // .long .Lcase-.Ltable), are entered from where the check cannot see: their state starts as start(false)
  const named = new Set();
  for (const l of fn.lines) {
    const s = l.raw.trim();
    if (/^\.(long|quad|4byte|8byte|word|int)\s/.test(s)) for (const m of s.matchAll(/(\.L[\w$.]+)/g)) named.add(m[1]);
  }
  const blind = blocks.map((bl, i) => i > 0 && (!preds[i].length || bl.labels.some((l) => named.has(l))));
  const inS = blocks.map(() => null);
  if (blocks.length) inS[0] = start(true);
  blocks.forEach((bl, i) => { if (blind[i]) inS[i] = start(false); });
  const outS = blocks.map(() => null);
  const work = blocks.map((_, i) => i);
  let guard = 0;
  while (work.length) {
    if (guard++ > 2000000) { console.log(`${file}: ${fn.name}: no fixpoint`); process.exit(2); }
    const i = work.shift();
    if (!inS[i]) continue;
    const st = copy(inS[i]);
    for (const x of blocks[i].insns) step(st, x);
    if (same(outS[i], st)) continue;
    outS[i] = st;
    for (const s of blocks[i].succ) {
      let j = preds[s].reduce((acc, p) => (outS[p] ? join(acc, outS[p]) : acc), null);
      if (s === 0) j = join(j, start(true));
      if (blind[s]) j = join(j, start(false));
      if (!same(inS[s], j)) { inS[s] = j; if (!work.includes(s)) work.push(s); }
    }
  }
  const bad = [];
  let loads = 0, stores = 0;
  blocks.forEach((bl, i) => {
    const st = copy(inS[i] || start(false));            // (a block the fixpoint never reached: nothing known)
    for (const x of bl.insns) {
      const r = step(st, x);
      if (r && r.access) {
        if (/^st/.test(x.op)) stores++; else loads++;
        if (r.tz < 2) bad.push({ n: x.n, insn: x.raw, tz: r.tz });
      }
    }
  });
  return { loads, stores, bad };
}

// every floating-point access of the listing must lie in a function the check found
{
  const inFuncs = funcs.reduce((n, fn) => n + fn.lines.filter((l) => FPLINE.test(l.raw)).length, 0);
  const inFile = text.filter((l) => FPLINE.test(l)).length;
  if (inFuncs !== inFile) {
    console.log(`${file}: ${inFile} floating-point accesses in the listing, ${inFuncs} in the functions found`);
    process.exit(2);
  }
}
let loads = 0, stores = 0, nbad = 0, nf = 0;
for (const fn of funcs) {
  if (want && !want.test(fn.name)) continue;
  nf++;
  const r = analyse(fn);
  // (every floating-point access of the function's text must have been looked at)
  const all = fn.lines.filter((l) => FPLINE.test(l.raw)).length;
  if (all !== r.loads + r.stores) {
    console.log(`${file}: ${fn.name}: ${r.loads + r.stores} accesses looked at, ${all} in its text`);
    process.exit(2);
  }
  loads += r.loads;
  stores += r.stores;
  for (const b of r.bad) {
    nbad++;
    console.log(`${file}: ${fn.name}: line ${b.n}: ${b.insn} (the address aligned to 2^${b.tz} at most: not provably a multiple of 4)`);
  }
}
if (want && !nf) {
  console.log(`${file}: no function matches ${only}`);
  process.exit(2);
}
if (nbad) {
  console.log(`PPU FLOATS BAD ${nbad} of ${loads + stores} accesses`);
  process.exit(1);
}
console.log(`PPU FLOATS OK ${loads + stores} accesses (${loads} loads, ${stores} stores) in ${nf} functions`);
