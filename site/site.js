// SPDX-License-Identifier: GPL-3.0-or-later
// The house, the language, the repository's stars and the demo, and what is counted once a visitor
// allowed analytics. The pages work without this.
(() => {
  const $ = s => document.querySelector(s), all = s => document.querySelectorAll(s);
  // Does nothing unless analytics.js has a yes. Every event is on the privacy
  // page (pv.s* in i18n/site/).
  const track = (name, params) => { if (window.zrTrack) window.zrTrack(name, params); };

  // The installer looks at the same place, so it opens in the same language.
  const keep = code => { try { localStorage.setItem('zigrouter-install-language', code); } catch (e) { /* not kept then */ } };
  all('[data-lang]').forEach(a => a.addEventListener('click', () => {
    keep(a.dataset.lang);
    if (!a.hasAttribute('aria-current')) track('lang_switch', { to_lang: a.lang });
  }));
  all('a[href$="install/"]').forEach(a => a.addEventListener('click', () => keep(document.documentElement.className)));

  // Which kind of place a link leads to, never its address.
  const PROJECT = 'https://github.com/ctsite/ZigRouter', OTHERS = { 'tasict.bobaboba.me': 'boba', 'paypal.me': 'paypal', 'kazebridge32.ctsite.cc': 'kazebridge', 'namibridge32.ctsite.cc': 'namibridge' };
  const kind = a => {
    if (/\/install\/$/.test(a.pathname) && a.host === location.host) return 'install';
    if (!a.href.startsWith(PROJECT)) return OTHERS[a.hostname] || '';
    const path = a.href.slice(PROJECT.length);
    return /^\/releases/.test(path) ? 'releases' : /^\/issues/.test(path) ? 'issues' : 'github';
  };
  for (const type of ['click', 'auxclick']) {
    document.addEventListener(type, e => {
      const a = e.button < 2 && e.target.closest('a[href]'), target = a && kind(a);
      if (target) track('link_click', { target });
    });
  }

  // The stars and forks beside the repository's name, from GitHub once a
  // session. None are shown for nought, or when GitHub doesn't answer.
  const repo = $('[data-gh]');
  const counts = facts => ['stars', 'forks'].forEach(k => {
    const el = repo.querySelector('[data-gh-' + k + ']'), n = facts[k];
    if (!(n > 0)) return;
    el.lastChild.textContent = n < 1000 ? n : (n / 1000).toFixed(n < 10000 ? 1 : 0).replace(/\.0$/, '') + 'k';
    el.hidden = false;
  });
  let known = null;
  try { known = JSON.parse(sessionStorage.getItem('zigrouter-gh')); } catch (e) { /* asked again */ }
  if (known) counts(known);
  else {
    fetch('https://api.github.com/repos/' + repo.dataset.gh).then(r => r.ok ? r.json() : Promise.reject(r.status)).then(j => {
      const facts = { stars: j.stargazers_count, forks: j.forks_count };
      try { sessionStorage.setItem('zigrouter-gh', JSON.stringify(facts)); } catch (e) { /* not kept then */ }
      counts(facts);
    }).catch(() => { /* no counts then */ });
  }

  const place = $('.place'), frame = $('#demo');
  if (!place) return;  // the privacy page has neither the house nor the demo
  const radio = s => $('#at-' + s);
  // An outlet in the drawing does what its button above does.
  place.querySelectorAll('.outlet').forEach(o => o.addEventListener('click', () => { radio(o.dataset.at).checked = true; }));
  // On arrival the house is dark for a moment, then ZigRouter goes in halfway.
  if (!matchMedia('(prefers-reduced-motion: reduce)').matches && radio('landing').checked && !location.hash) {
    let touched = false;
    place.addEventListener('change', () => { touched = true; });
    place.addEventListener('click', () => { touched = true; });
    radio('none').checked = true;
    setTimeout(() => {
      place.classList.add('moves');
      setTimeout(() => { if (!touched) radio('landing').checked = true; }, 60);
    }, 1300);
  } else place.classList.add('moves');

  $('#again').addEventListener('click', () => { frame.src = frame.src; });
  // That somebody tried the demo, once for each visit, not what they did.
  let used = false;
  const watch = () => frame.contentWindow.addEventListener('pointerdown', () => { if (!used) track('demo_use'); used = true; });
  frame.addEventListener('load', watch);
  watch();
})();
