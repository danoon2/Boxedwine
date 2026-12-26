const config = /*@@ARCHIVES@@*/{};
const params = new URLSearchParams(location.search);
const app = params.get('app') || params.get('overlay');
const root = config.roots[params.get('root')];
const mode = location.pathname.split('/').at(-2).toUpperCase();
const title = config.apps[app]?.title || app || 'Boxedwine';
const header = document.createElement('header');
header.className = 'demo-heading';
header.innerHTML = '<a href="../">← Demos</a><strong></strong><small></small>';
header.querySelector('strong').textContent = title;
header.querySelector('small').textContent = config.branch + ' #' + config.build + ' · ' + mode +
  (root?.version ? ' · FS ' + root.version : '');
const downloads = document.createElement('div');
downloads.className = 'demo-downloads';
const rows = new Map();

function progress(entry, status, bytes) {
  let row = rows.get(entry.key);
  if (!row) {
    row = document.createElement('label');
    row.innerHTML = '<span></span><progress></progress><small></small>';
    row.querySelector('span').textContent = entry.kind === 'filesystem' ? 'System files' : 'Demo files';
    row.title = entry.name;
    row.started = performance.now();
    downloads.append(row);
    rows.set(entry.key, row);
  }
  const bar = row.querySelector('progress');
  row.classList.toggle('downloading', status === 'Downloading');
  bar.max = entry.bytes;
  bar.value = bytes;
  let text = (entry.bytes / 1048576).toFixed(1) + ' MB · ' + status;
  if (status === 'Downloading' && bytes) {
    const speed = bytes * 1000 / Math.max(1, performance.now() - row.started);
    text = Math.floor(bar.position * 100) + '% · ' + (speed / 1048576).toFixed(1) + ' MB/s · ' +
      Math.ceil(Math.max(0, entry.bytes - bytes) / speed) + 's left';
  }
  row.querySelector('small').textContent = text;
}

installDemoCache(config, progress);
document.addEventListener('DOMContentLoaded', () => {
  document.title = title + ' · ' + mode + ' · Boxedwine';
  document.body.prepend(header);
  document.querySelector('#loading').append(downloads);
});
