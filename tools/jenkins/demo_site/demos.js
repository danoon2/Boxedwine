// Keep real launch URLs in the HTML for bookmarks and non-scripted clients.
(() => {
  const search = document.querySelector('#demo-search');
  const sort = document.querySelector('#demo-sort');
  const results = document.querySelector('.demo-results');
  const empty = document.querySelector('.demo-empty');
  const filters = [...document.querySelectorAll('[data-type]')];
  const layouts = document.querySelectorAll('[data-view]');
  const params = new URLSearchParams(location.search);
  let type = filters.find(b => b.dataset.type === params.get('type'))?.dataset.type || 'All';
  let layout = params.get('view') === 'list' ? 'list' : 'grid';
  search.value = (params.get('q') || '').slice(0, 200);
  if ([...sort.options].some(o => o.value === params.get('sort'))) sort.value = params.get('sort');

  const normalize = text => text.toLowerCase().replace(/[^a-z0-9]+/g, ' ').trim();
  const entries = [...results.children].map(card => {
    const img = card.querySelector('img');
    const primary = card.querySelector('a[data-mode="st-jit"]');
    if (primary) {
      const link = primary.cloneNode(false);
      link.className = 'demo-thumbnail';
      link.removeAttribute('data-mode');
      link.tabIndex = -1; // Already in the keyboard order in the action row.
      const preview = img.parentElement;
      link.append(...preview.childNodes);
      preview.replaceWith(link);
    }
    const failed = () => img.remove();
    img.addEventListener('error', failed);
    if (img.complete && !img.naturalWidth) failed();
    return {
      card, title: card.querySelector('h2').textContent,
      year: Number(card.dataset.year),
      words: normalize(card.querySelector('.demo-copy').textContent)
    };
  });

  function compare(a, b) {
    const byTitle = a.title.localeCompare(b.title, 'en', {numeric: true});
    if (sort.value === 'title') return byTitle;
    if (!a.year || !b.year) return Number(!a.year) - Number(!b.year) || byTitle;
    return (sort.value === 'year' ? a.year - b.year : b.year - a.year) || byTitle;
  }

  function display(writeLocation = true) {
    const words = normalize(search.value).split(' ');
    const matches = entries.filter(({card, words: text}) => {
      const included = type === 'Joystick' ? card.hasAttribute('data-controller') :
        type === 'All' || card.dataset.category === type;
      return included && words.every(w => text.includes(w));
    });
    for (const b of filters) b.setAttribute('aria-pressed', b.dataset.type === type);
    for (const b of layouts) b.setAttribute('aria-pressed', b.dataset.view === layout);
    document.querySelector('.demo-count').textContent = matches.length + (matches.length === 1 ? ' demo' : ' demos');
    results.className = 'demo-results as-' + layout;
    results.replaceChildren(...matches.sort(compare).map(entry => entry.card));
    empty.hidden = matches.length !== 0;
    if (writeLocation) {
      const state = new URLSearchParams();
      if (search.value.trim()) state.set('q', search.value.trim());
      if (type !== 'All') state.set('type', type);
      if (sort.value !== 'title') state.set('sort', sort.value);
      if (layout !== 'grid') state.set('view', layout);
      history.replaceState(null, '', location.pathname + (state.size ? '?' + state : ''));
    }
  }
  search.oninput = () => display();
  sort.onchange = () => display();
  for (const b of filters) b.onclick = () => { type = b.dataset.type; display(); };
  for (const b of layouts) b.onclick = () => { layout = b.dataset.view; display(); };
  empty.querySelector('button').onclick = () => { search.value = ''; type = 'All'; display(); search.focus(); };
  document.querySelector('.demo-top').onclick = () => {
    window.scrollTo(0, 0);
    search.focus({preventScroll: true});
  };
  display(false);
})();
