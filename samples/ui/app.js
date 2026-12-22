'use strict';

yurba.on('api', (name) => { document.getElementById('api').textContent = name; });
yurba.send('ready');

let clicks = 0;

document.getElementById('click').addEventListener('click', () => {
  document.getElementById('count').textContent = ++clicks + (clicks === 1 ? ' click' : ' clicks');
});
