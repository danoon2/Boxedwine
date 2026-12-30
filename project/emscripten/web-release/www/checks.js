// Keep normal links usable even without JavaScript or isolation on the index page.
const notice = document.querySelector('#notice');
if (location.protocol === 'file:') {
    notice.innerHTML = 'Start the launcher for your computer in the extracted folder. <a href="guide.html">See instructions</a>.';
    document.querySelectorAll('.choices a').forEach(link => link.href = 'guide.html');
} else if (!window.crossOriginIsolated || typeof SharedArrayBuffer === 'undefined') {
    notice.innerHTML = 'Use ST-JIT or ST here. <a href="guide.html#apache">Enable isolation</a> for MT and AudioWorklet.';
    document.querySelectorAll('.choices a[href^="mt"]').forEach(link => {
        link.removeAttribute('href');
        link.setAttribute('aria-disabled', 'true');
    });
}
notice.hidden = !notice.textContent;
