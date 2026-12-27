// SPDX-License-Identifier: GPL-3.0-or-later
// The house, the language and the demo. The page works without this.
(() => {
  const $ = s => document.querySelector(s), radio = s => $('#at-' + s), place = $('.place');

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

  // The installer looks at the same place, so it opens in the same language.
  const keep = code => { try { localStorage.setItem('zigrouter-install-language', code); } catch (e) { /* not kept then */ } };
  document.querySelectorAll('[data-lang]').forEach(a => a.addEventListener('click', () => keep(a.dataset.lang)));
  document.querySelectorAll('a[href$="install/"]').forEach(a => a.addEventListener('click', () => keep(document.documentElement.className)));

  $('#again').addEventListener('click', () => { const f = $('#demo'); f.src = f.src; });
})();
