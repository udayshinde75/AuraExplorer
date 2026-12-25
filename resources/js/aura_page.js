// Runs in an isolated JavaScript world: it sees the page's DOM, but the page can neither see nor change
// anything defined here. Every function returns plain data. Text found here is untrusted.
(() => {
  'use strict';
  if (window.__aura) return;

  const MAX_CHARS = 400000, MAX_NODES = 60000, MAX_MS = 1500;
  const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'SVG', 'CANVAS', 'IFRAME', 'OBJECT', 'EMBED',
    'VIDEO', 'AUDIO', 'NAV', 'ASIDE', 'FOOTER', 'FORM', 'BUTTON', 'INPUT', 'SELECT', 'TEXTAREA', 'DIALOG', 'MENU',
    'LINK', 'META']);
  const JUNK = /(^|[\s_-])(ad|ads|advert\w*|sponsor\w*|promo\w*|cookie\w*|consent|newsletter|subscribe|social|share|sidebar|breadcrumbs?|related|popup|modal|banner|toc)($|[\s_-])/i;
  const JUNK_ROLES = new Set(['navigation', 'banner', 'contentinfo', 'complementary', 'dialog', 'search']);

  // ---- elements ---------------------------------------------------------------------------------------

  const byRef = new Map(), refs = new WeakMap();
  let next = 1;
  const refOf = (el) => {
    let ref = refs.get(el);
    if (!ref) {
      ref = 'e' + next++;
      refs.set(el, ref);
      byRef.set(ref, new WeakRef(el));
    }
    return ref;
  };
  const elementOf = (ref) => {
    const el = byRef.get(ref)?.deref();
    return el && el.isConnected ? el : null;
  };

  const squash = (text) => text.replace(/\s+/g, ' ').trim();

  // Text that a person cannot see is a favourite place for instructions aimed at an AI, so it is left out.
  const hidden = (el) => {
    if (el.hidden || el.getAttribute('aria-hidden') === 'true') return true;
    const style = getComputedStyle(el);
    if (style.display === 'none' || style.visibility !== 'visible' || parseFloat(style.opacity) < 0.05) return true;
    if (style.display === 'contents') return false;
    if (parseFloat(style.fontSize) < 2) return true;
    if (style.position === 'absolute' || style.position === 'fixed') {
      const box = el.getBoundingClientRect();
      if (box.right + scrollX < 0 || box.bottom + scrollY < 0) return true;
      if (box.width <= 1 && box.height <= 1 && style.overflow !== 'visible') return true;
    }
    return false;
  };

  const junk = (el) => {
    if (el === document.body || el.tagName === 'MAIN' || el.tagName === 'ARTICLE') return false;
    if (JUNK_ROLES.has(el.getAttribute('role'))) return true;
    const label = (typeof el.className === 'string' ? el.className : '') + ' ' + el.id;
    return JUNK.test(label) && !el.querySelector('main, article');
  };

  const childrenOf = (el) => {
    if (el.shadowRoot) return el.shadowRoot.childNodes;
    if (el.tagName === 'SLOT') {
      const assigned = el.assignedNodes();
      if (assigned.length) return assigned;
    }
    return el.childNodes;
  };

  const chooseRoot = () => {
    const size = (el) => el.textContent.length;
    const total = size(document.body) || 1;
    let best = null;
    for (const el of document.querySelectorAll('main, [role=main], article')) {
      if (!hidden(el) && (!best || size(el) > size(best))) best = el;
    }
    // A small <article> on a page full of other text is a teaser, not the content.
    return best && size(best) > 0.2 * total ? best : document.body;
  };

  // ---- content ----------------------------------------------------------------------------------------

  const content = () => {
    const sections = [];
    let heading = '', level = 0, lines = [], inline = '', prefix = '';
    let chars = 0, nodes = 0, truncated = false;
    const deadline = performance.now() + MAX_MS;

    const endLine = () => {
      const text = squash(inline);
      inline = '';
      if (!text) return;
      lines.push(prefix + text);
      prefix = '';
      chars += text.length;
    };
    const endSection = () => {
      endLine();
      if (lines.length || heading) sections.push({ heading: heading.slice(0, 1000), level, text: lines.join('\n') });
      lines = [];
    };

    const walk = (el) => {
      for (const node of childrenOf(el)) {
        if (truncated) return;
        if (++nodes > MAX_NODES || chars > MAX_CHARS || (nodes % 200 === 0 && performance.now() > deadline)) {
          truncated = true;
          return;
        }
        if (node.nodeType === Node.TEXT_NODE) {
          inline += node.data;
          continue;
        }
        if (node.nodeType !== Node.ELEMENT_NODE) continue;
        const tag = node.tagName.toUpperCase();
        if (SKIP.has(tag) || hidden(node) || junk(node)) continue;
        if (/^H[1-6]$/.test(tag)) {
          endSection();
          heading = squash(node.textContent);
          level = Number(tag[1]);
        } else if (tag === 'PRE') {
          endLine();
          const code = node.innerText.replace(/\s+$/, '');
          if (code) lines.push('```\n' + code + '\n```');
          chars += code.length;
        } else if (tag === 'BR') {
          endLine();
        } else if (tag === 'IMG') {
          if (node.alt && node.alt.length > 15) inline += ` [Image: ${node.alt}] `;
        } else if (tag === 'TR') {
          endLine();
          const cells = [...node.cells].map((c) => squash(c.innerText));
          if (cells.some(Boolean)) lines.push(cells.join(' | '));
          chars += cells.join('').length;
        } else {
          const block = !getComputedStyle(node).display.startsWith('inline');
          if (block) endLine();
          if (tag === 'LI') prefix = '- ';
          walk(node);
          if (block) {
            endLine();
            prefix = '';
          } else if (tag === 'TD' || tag === 'TH') {
            inline += ' ';
          }
        }
      }
    };

    if (document.body) walk(chooseRoot());
    endSection();
    const meta = (selector) => document.querySelector(selector)?.content ?? '';
    return {
      url: location.href,
      title: document.title,
      description: meta('meta[name=description i]') || meta('meta[property="og:description"]'),
      language: document.documentElement.lang || '',
      type: document.contentType,
      selection: String(getSelection() ?? '').slice(0, 100000),
      sections: sections.slice(0, 2000),
      truncated: truncated || sections.length > 2000,
    };
  };

  // ---- links and controls -----------------------------------------------------------------------------

  const SENSITIVE_AUTOCOMPLETE = /(^|\s)(current-password|new-password|one-time-code|cc-\S+)(\s|$)/;
  const SENSITIVE_NAME = /passw|passcode|secret|cvv|cvc|card.?num|iban|\bpin\b|\bssn\b|\botp\b/i;
  const TEXT_TYPES = new Set(['text', 'search', 'email', 'url', 'tel', 'number', 'date', 'time', 'month', 'week',
    'datetime-local']);

  const labelOf = (el) => squash(
    el.getAttribute('aria-label') || [...(el.labels ?? [])].map((l) => l.innerText).join(' ') || el.placeholder ||
    el.innerText || (['submit', 'button', 'reset'].includes(el.type) ? el.value : '') || el.title || el.alt ||
    el.name || '').slice(0, 200);

  const kindOf = (el) => {
    const tag = el.tagName, role = el.getAttribute('role');
    if (tag === 'A' && el.href) return 'link';
    if (tag === 'SUMMARY') return 'toggle';
    if (role === 'tab') return 'tab';
    if (tag === 'SELECT') return 'select';
    if (tag === 'TEXTAREA' || el.isContentEditable) return 'text input';
    if (tag === 'INPUT') {
      if (el.type === 'submit' || el.type === 'image') return 'submit';
      if (el.type === 'checkbox' || el.type === 'radio') return 'checkbox';
      if (TEXT_TYPES.has(el.type)) return 'text input';
      return el.type === 'button' || el.type === 'reset' ? 'button' : 'unsupported';
    }
    if (tag === 'BUTTON' && el.form && el.type !== 'button') return 'submit';
    // Opening and closing something visible. Inside a form it could still belong to a submission.
    if (el.hasAttribute('aria-expanded') && !el.closest('form')) return 'toggle';
    return 'button';
  };

  const sensitive = (el) => {
    if (el.type === 'password' || el.type === 'file' || el.type === 'hidden') return true;
    return SENSITIVE_AUTOCOMPLETE.test(el.autocomplete || '') || SENSITIVE_NAME.test(`${el.name} ${el.id} ${labelOf(el)}`);
  };

  const shown = (el) => el.getClientRects().length > 0 && !hidden(el);

  const describe = (ref) => {
    const el = elementOf(ref);
    if (!el) return { found: false };
    const kind = kindOf(el);
    return {
      found: true, ref, kind, label: labelOf(el), visible: shown(el), disabled: !!el.disabled,
      url: kind === 'link' ? el.href : '', download: kind === 'link' && el.hasAttribute('download'),
      sensitive: ['text input', 'select', 'unsupported'].includes(kind) && sensitive(el),
      formAction: el.form ? String(el.form.action ?? '') : '', formMethod: el.form ? String(el.form.method ?? '') : '',
    };
  };

  const links = () => {
    const seen = new Set(), result = [];
    for (const el of document.querySelectorAll('a[href]')) {
      if (result.length >= 400) break;
      if (!/^https?:$/.test(el.protocol)) continue;
      const url = el.href.split('#')[0];
      if (seen.has(url) || url === location.href.split('#')[0] || !shown(el)) continue;
      const text = labelOf(el);
      if (!text) continue;
      seen.add(url);
      result.push({ ref: refOf(el), text, url: el.href });
    }
    return result;
  };

  const CONTROLS = 'button, input, textarea, select, summary, [role=button], [role=tab], [aria-expanded], [contenteditable=""], [contenteditable=true]';
  const controls = () => {
    const result = [];
    for (const el of document.querySelectorAll(CONTROLS)) {
      if (result.length >= 80) break;
      if (el.disabled || !shown(el)) continue;
      const kind = kindOf(el);
      if (kind === 'link' || kind === 'unsupported' || (kind !== 'button' && kind !== 'submit' && sensitive(el))) continue;
      result.push({ ref: refOf(el), kind, label: labelOf(el) });
    }
    return result;
  };

  // ---- actions ----------------------------------------------------------------------------------------

  // `expected` is what describe() returned when the action was judged. If the element changed since, the
  // judgement does not apply to it any more.
  const unchanged = (expected) => {
    const now = describe(expected.ref);
    return now.found && now.visible && !now.disabled &&
      ['kind', 'label', 'url', 'formAction', 'sensitive'].every((k) => now[k] === expected[k]);
  };

  const click = (expected) => {
    if (!unchanged(expected)) return { ok: false, error: 'The element is gone or has changed.' };
    const el = elementOf(expected.ref);
    el.scrollIntoView({ block: 'center' });
    el.click();
    return { ok: true };
  };

  const fill = (expected, value) => {
    if (!unchanged(expected)) return { ok: false, error: 'The element is gone or has changed.' };
    const el = elementOf(expected.ref);
    if (sensitive(el)) return { ok: false, error: 'This field is protected.' };
    el.scrollIntoView({ block: 'center' });
    el.focus();
    if (el.tagName === 'SELECT') {
      const option = [...el.options].find((o) => o.value === value || squash(o.text).toLowerCase() === value.toLowerCase());
      if (!option) return { ok: false, error: 'There is no such option.' };
      el.value = option.value;
    } else if (el.isContentEditable) {
      el.textContent = value;
    } else {
      // Frameworks replace the value property on the instance, so the prototype's setter is used.
      const proto = el.tagName === 'TEXTAREA' ? HTMLTextAreaElement.prototype : HTMLInputElement.prototype;
      Object.getOwnPropertyDescriptor(proto, 'value').set.call(el, value);
    }
    el.dispatchEvent(new Event('input', { bubbles: true }));
    el.dispatchEvent(new Event('change', { bubbles: true }));
    return { ok: true };
  };

  const scroll = (direction) => {
    const page = innerHeight * 0.85, end = document.documentElement.scrollHeight;
    const top = { up: scrollY - page, down: scrollY + page, top: 0, bottom: end }[direction] ?? scrollY;
    window.scrollTo({ top, behavior: 'instant' });
    return { ok: true, position: Math.round(scrollY), height: end, atEnd: scrollY + innerHeight >= end - 2 };
  };

  // Changes when the page changes, and costs almost nothing. Decides whether a cached extraction is current.
  const state = () => ({
    fingerprint: [location.href, document.title, document.getElementsByTagName('*').length,
      document.body?.textContent.length ?? 0].join('|'),
    selection: String(getSelection() ?? '').slice(0, 100000),
    type: document.contentType,
  });

  Object.defineProperty(window, '__aura', {
    value: Object.freeze({ content, links, controls, describe, click, fill, scroll, state }),
  });
})();
