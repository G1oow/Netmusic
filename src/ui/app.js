(function () {
  'use strict';

  var bridge = (window.chrome && window.chrome.webview) ? window.chrome.webview : null;

  function $(id) {
    return document.getElementById(id);
  }

  var els = {
    versionBadge: $('versionBadge'),
    authPill: $('authPill'),
    authText: $('authText'),
    settingsButton: $('settingsButton'),
    linkInput: $('linkInput'),
    clearInputButton: $('clearInputButton'),
    parseButton: $('parseButton'),
    statusStrip: $('statusStrip'),
    stageLabel: $('stageLabel'),
    progressText: $('progressText'),
    progressFill: $('progressFill'),
    cancelButton: $('cancelButton'),
    errorBanner: $('errorBanner'),
    bannerIcon: $('bannerIcon'),
    errorText: $('errorText'),
    errorClose: $('errorClose'),
    emptyState: $('emptyState'),
    trackCard: $('trackCard'),
    coverImg: $('coverImg'),
    qualityBadge: $('qualityBadge'),
    trackTitle: $('trackTitle'),
    trackArtists: $('trackArtists'),
    trackAlbum: $('trackAlbum'),
    durationChip: $('durationChip'),
    sizeChip: $('sizeChip'),
    cachedChip: $('cachedChip'),
    downgradeChip: $('downgradeChip'),
    qualityNote: $('qualityNote'),
    dropZone: $('dropZone'),
    dropSub: $('dropSub'),
    dropFile: $('dropFile'),
    dropFileName: $('dropFileName'),
    dropFileSize: $('dropFileSize'),
    footerStatus: $('footerStatus'),
    footerDir: $('footerDir'),
    scrim: $('scrim'),
    settingsPanel: $('settingsPanel'),
    settingsClose: $('settingsClose'),
    cookieInput: $('cookieInput'),
    qualitySelect: $('qualitySelect'),
    fontSelect: $('fontSelect'),
    dataDirText: $('dataDirText'),
    saveSettings: $('saveSettings'),
    clearCache: $('clearCache'),
    saveStatus: $('saveStatus')
  };

  var state = {
    settings: { cookie: '', quality: 'lossless', font: '', fonts: [] },
    track: null,
    busy: false,
    dragging: false,
    fetchId: 0,
    dragId: 0,
    nextId: 1,
    pending: {}
  };

  var dragFallbackTimer = 0;
  var layoutTimer = 0;

  // ---------- helpers ----------

  function stageName(stage) {
    switch (stage) {
      case 'parse': return '解析链接';
      case 'detail': return '获取曲目详情';
      case 'url': return '获取音频地址';
      case 'download': return '下载音频';
      default: return '处理中…';
    }
  }

  function qualitySettingLabel(quality) {
    switch (quality) {
      case 'lossless': return '无损 FLAC';
      case 'exhigh': return '320k MP3';
      case 'standard': return '128k MP3';
      default: return quality || '默认';
    }
  }

  function qualityLabel(url) {
    url = url || {};
    var type = String(url.type || '').toLowerCase();
    var br = Number(url.br) || 0;
    if (type === 'flac') return 'FLAC';
    if (br >= 300000) return '320K MP3';
    if (br >= 180000) return Math.round(br / 1000) + 'K MP3';
    if (br >= 120000) return '128K MP3';
    if (type) return type.toUpperCase();
    return 'MP3';
  }

  function formatBytes(bytes) {
    var n = Number(bytes);
    if (!isFinite(n) || n <= 0) return '—';
    if (n < 1024) return Math.round(n) + ' B';
    var units = ['KB', 'MB', 'GB'];
    var value = n;
    var unit = 'B';
    for (var i = 0; i < units.length; i++) {
      value = value / 1024;
      unit = units[i];
      if (value < 1024) break;
    }
    return (value >= 100 ? value.toFixed(0) : value.toFixed(1)) + ' ' + unit;
  }

  function formatDuration(ms) {
    var total = Math.round(Number(ms) / 1000);
    if (!isFinite(total) || total <= 0) return '--:--';
    var m = Math.floor(total / 60);
    var s = total % 60;
    return (m < 10 ? '0' : '') + m + ':' + (s < 10 ? '0' : '') + s;
  }

  function baseName(path) {
    if (!path) return '';
    var parts = String(path).split(/[\\/]/);
    return parts[parts.length - 1] || '';
  }

  function escapeHtml(value) {
    return String(value)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function setFooter(text) {
    els.footerStatus.textContent = text || '就绪';
  }

  function setSaveStatus(text, kind) {
    els.saveStatus.textContent = text || '';
    els.saveStatus.className = 'save-status' + (kind ? ' ' + kind : '');
  }

  function hideError() {
    els.errorBanner.classList.add('hidden');
  }

  function showBanner(level, text) {
    var cls = level === 'warn' ? 'banner-warn' : (level === 'info' ? 'banner-info' : 'banner-error');
    els.errorBanner.className = 'banner ' + cls;
    els.bannerIcon.textContent = level === 'info' ? 'i' : '!';
    els.errorText.textContent = text;
  }

  // ---------- bridge transport ----------

  function send(msg) {
    if (!bridge) return false;
    try {
      bridge.postMessage(msg);
      return true;
    } catch (err) {
      return false;
    }
  }

  function request(type, payload, timeoutMs) {
    return new Promise(function (resolve) {
      if (!bridge) {
        resolve({ ok: false, message: '未连接到插件宿主' });
        return;
      }
      var id = state.nextId++;
      var msg = { type: type, id: id };
      if (payload !== undefined) msg.payload = payload;
      var timer = setTimeout(function () {
        if (state.pending[id]) {
          delete state.pending[id];
          resolve({ ok: false, message: '宿主响应超时' });
        }
      }, timeoutMs || 8000);
      state.pending[id] = { resolve: resolve, timer: timer };
      try {
        bridge.postMessage(msg);
      } catch (err) {
        clearTimeout(timer);
        delete state.pending[id];
        resolve({ ok: false, message: '发送消息失败' });
      }
    });
  }

  function settleRequest(data) {
    if (!data || typeof data.id !== 'number') return false;
    var pending = state.pending[data.id];
    if (!pending) return false;
    clearTimeout(pending.timer);
    delete state.pending[data.id];
    pending.resolve(data);
    return true;
  }

  function postLayout() {
    if (!bridge) return;
    var w = Math.round(window.innerWidth || document.documentElement.clientWidth || 0);
    var h = Math.round(window.innerHeight || document.documentElement.clientHeight || 0);
    if (w <= 0 || h <= 0) return;
    send({
      type: 'layout',
      payload: {
        width: w,
        height: h,
        minWidth: 560,
        minHeight: 460,
        dpr: window.devicePixelRatio || 1
      }
    });
  }

  function scheduleLayout() {
    clearTimeout(layoutTimer);
    layoutTimer = setTimeout(postLayout, 150);
  }

  // ---------- settings ----------

  function applyFont(name) {
    var trimmed = typeof name === 'string' ? name.trim() : '';
    if (!trimmed) {
      document.documentElement.style.removeProperty('--ui-font');
      return;
    }
    var safe = trimmed.replace(/["\\]/g, '');
    document.documentElement.style.setProperty(
      '--ui-font',
      '"' + safe + '", "Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei", sans-serif'
    );
  }

  function populateFonts(fonts, selected) {
    var list = Array.isArray(fonts) ? fonts : [];
    var html = '<option value="">系统默认</option>';
    var seen = {};
    for (var i = 0; i < list.length; i++) {
      var name = typeof list[i] === 'string' ? list[i] : '';
      if (!name || seen[name]) continue;
      seen[name] = true;
      html += '<option value="' + escapeHtml(name) + '">' + escapeHtml(name) + '</option>';
    }
    var sel = typeof selected === 'string' ? selected : '';
    if (sel && !seen[sel]) {
      html += '<option value="' + escapeHtml(sel) + '">' + escapeHtml(sel) + '</option>';
    }
    els.fontSelect.innerHTML = html;
    els.fontSelect.value = sel;
    if (els.fontSelect.value !== sel) els.fontSelect.value = '';
  }

  function updateAuthPill() {
    var set = !!(state.settings.cookie && state.settings.cookie.trim());
    els.authPill.classList.toggle('on', set);
    els.authPill.title = set ? '已设置登录态 Cookie' : '未设置登录态 Cookie';
    els.authText.textContent = set ? '已设置登录态' : '未登录';
  }

  function applySettings(payload, opts) {
    opts = opts || {};
    payload = payload || {};
    var s = state.settings;
    s.cookie = typeof payload.cookie === 'string' ? payload.cookie : '';
    var q = String(payload.quality || '').toLowerCase();
    s.quality = (q === 'exhigh' || q === 'standard' || q === 'lossless') ? q : 'lossless';
    s.font = typeof payload.font === 'string' ? payload.font : '';
    s.fonts = Array.isArray(payload.fonts)
      ? payload.fonts.filter(function (f) { return typeof f === 'string' && f.length > 0; })
      : [];
    if (typeof payload.version === 'string' && payload.version) {
      els.versionBadge.textContent = 'v' + payload.version;
    }
    if (typeof payload.dataDir === 'string' && payload.dataDir) {
      els.dataDirText.textContent = payload.dataDir;
      els.footerDir.textContent = payload.dataDir;
      els.footerDir.title = '运行时数据目录：' + payload.dataDir;
    }
    els.cookieInput.value = s.cookie;
    els.qualitySelect.value = s.quality;
    populateFonts(s.fonts, s.font);
    applyFont(s.font);
    updateAuthPill();
    if (opts.ack) {
      send({
        type: 'settingsAck',
        ok: true,
        payload: {
          quality: s.quality,
          font: s.font,
          fontCount: s.fonts.length,
          version: typeof payload.version === 'string' ? payload.version : ''
        }
      });
    }
    if (opts.layout) postLayout();
  }

  function openSettings() {
    els.cookieInput.value = state.settings.cookie || '';
    els.qualitySelect.value = state.settings.quality || 'lossless';
    populateFonts(state.settings.fonts, state.settings.font);
    els.settingsPanel.setAttribute('aria-hidden', 'false');
    els.scrim.classList.remove('hidden');
    setSaveStatus('', '');
    if (!state.settings.fonts.length && bridge) {
      request('getFonts').then(function (res) {
        if (res && res.payload && Array.isArray(res.payload.fonts)) {
          state.settings.fonts = res.payload.fonts;
          populateFonts(state.settings.fonts, state.settings.font);
        }
      });
    }
  }

  function closeSettings() {
    els.settingsPanel.setAttribute('aria-hidden', 'true');
    els.scrim.classList.add('hidden');
  }

  function onSaveSettings() {
    if (!bridge) {
      setSaveStatus('未连接到插件宿主', 'err');
      return;
    }
    els.saveSettings.disabled = true;
    setSaveStatus('保存中…', '');
    var payload = {
      cookie: els.cookieInput.value || '',
      quality: els.qualitySelect.value || 'lossless',
      font: els.fontSelect.value || ''
    };
    request('saveSettings', payload).then(function (res) {
      if (!res || !res.ok) {
        els.saveSettings.disabled = false;
        setSaveStatus((res && res.message) || '保存失败', 'err');
        return;
      }
      request('getSettings').then(function (saved) {
        els.saveSettings.disabled = false;
        if (saved && saved.payload) {
          applySettings(saved.payload, { ack: false, layout: false });
          setSaveStatus('已保存 · 音质 ' + qualitySettingLabel(state.settings.quality), 'ok');
        } else {
          state.settings.quality = res.quality || payload.quality;
          state.settings.font = typeof res.font === 'string' ? res.font : payload.font;
          state.settings.cookie = payload.cookie;
          applyFont(state.settings.font);
          updateAuthPill();
          setSaveStatus('已保存', 'ok');
        }
      });
    });
  }

  function onClearCache() {
    if (!bridge) {
      setSaveStatus('未连接到插件宿主', 'err');
      return;
    }
    els.clearCache.disabled = true;
    setSaveStatus('清理中…', '');
    request('clearCache', undefined, 15000).then(function (res) {
      els.clearCache.disabled = false;
      if (res && res.ok) {
        var n = Number(res.removedFiles) || 0;
        setSaveStatus('已清理缓存：删除 ' + n + ' 个文件', 'ok');
        if (state.track) {
          state.track.filePath = '';
          state.track.cached = false;
          els.dropFile.classList.add('hidden');
          els.cachedChip.classList.add('hidden');
          els.downgradeChip.classList.add('hidden');
          els.sizeChip.textContent = '—';
          els.qualityNote.textContent = '缓存已清空，如需继续拖拽请重新解析该曲目';
          els.qualityNote.classList.remove('hidden');
          refreshDropZone();
          setFooter('缓存已清理，请重新解析');
        }
      } else {
        setSaveStatus((res && res.message) || '清理缓存失败', 'err');
      }
    });
  }

  // ---------- parse / fetch ----------

  function updateProgress(got, total) {
    els.stageLabel.textContent = stageName('download');
    if (total > 0) {
      var pct = Math.max(0, Math.min(100, Math.round((got / total) * 100)));
      els.progressFill.classList.remove('indeterminate');
      els.progressFill.style.width = pct + '%';
      els.progressText.textContent = pct + '% · ' + formatBytes(got) + ' / ' + formatBytes(total);
    } else {
      els.progressFill.classList.add('indeterminate');
      els.progressFill.style.width = '';
      els.progressText.textContent = got > 0 ? formatBytes(got) : '';
    }
  }

  function startResolve() {
    if (state.busy) return;
    var text = (els.linkInput.value || '').trim();
    if (!text) {
      showBanner('warn', '请先粘贴网易云音乐单曲分享链接或整段分享文案');
      els.linkInput.focus();
      return;
    }
    if (!bridge) {
      showBanner('error', '未连接到插件宿主，请在 FL Studio 中打开插件界面');
      return;
    }
    hideError();
    state.busy = true;
    state.fetchId = state.nextId++;
    els.parseButton.disabled = true;
    els.cancelButton.disabled = false;
    els.cancelButton.textContent = '取消';
    els.statusStrip.classList.remove('hidden');
    els.stageLabel.textContent = stageName('parse');
    els.progressText.textContent = '';
    els.progressFill.classList.add('indeterminate');
    els.progressFill.style.width = '';
    setFooter('解析中…');
    if (!send({ type: 'resolve', id: state.fetchId, payload: { text: text } })) {
      state.busy = false;
      state.fetchId = 0;
      els.parseButton.disabled = false;
      els.statusStrip.classList.add('hidden');
      showBanner('error', '发送解析请求失败');
      setFooter('解析失败');
    }
  }

  function handleFetchEvent(msg) {
    if (!state.fetchId || msg.id !== state.fetchId) return;
    if (msg.event === 'stage') {
      els.stageLabel.textContent = stageName(msg.stage);
      els.progressText.textContent = '';
      els.progressFill.classList.add('indeterminate');
      els.progressFill.style.width = '';
    } else if (msg.event === 'progress') {
      updateProgress(Number(msg.got) || 0, Number(msg.total) || 0);
    }
  }

  function handleFetchResult(msg) {
    if (!state.fetchId || msg.id !== state.fetchId) return;
    state.busy = false;
    state.fetchId = 0;
    els.parseButton.disabled = false;
    els.cancelButton.disabled = false;
    els.cancelButton.textContent = '取消';
    els.statusStrip.classList.add('hidden');
    els.progressFill.classList.remove('indeterminate');
    els.progressFill.style.width = '';

    if (msg.ok) {
      hideError();
      state.track = {
        filePath: typeof msg.filePath === 'string' ? msg.filePath : '',
        fileSize: Number(msg.fileSize) || 0,
        cached: !!msg.cached,
        downgraded: !!msg.downgraded,
        qualityNote: typeof msg.qualityNote === 'string' ? msg.qualityNote : '',
        track: (msg.track && typeof msg.track === 'object') ? msg.track : {},
        url: (msg.url && typeof msg.url === 'object') ? msg.url : {}
      };
      renderTrack();
      setFooter('解析完成 · 可将音频拖入 FL Studio');
      return;
    }

    var kind = msg.errorKind || 'api';
    var text = typeof msg.message === 'string' ? msg.message : '';
    if (kind === 'cancel') {
      showBanner('info', text || '已取消下载');
      setFooter('已取消');
    } else if (kind === 'vip') {
      showBanner('warn', text || '该曲目需要黑胶 VIP 登录态，请在设置中粘贴包含 MUSIC_U 的 Cookie 后重试。');
      setFooter('需要黑胶 VIP 登录态');
    } else if (kind === 'busy') {
      showBanner('warn', text || '已有任务正在进行，请稍候');
      setFooter('任务进行中');
    } else {
      var prefix = { parse: '链接解析失败', api: '接口请求失败', network: '网络异常', download: '下载失败' }[kind] || '解析失败';
      showBanner('error', prefix + (text ? '：' + text : ''));
      setFooter(prefix);
    }
  }

  function renderTrack() {
    var t = state.track;
    if (!t) return;
    var info = t.track || {};
    var url = t.url || {};

    els.emptyState.classList.add('hidden');
    els.trackCard.classList.remove('hidden');

    var title = (typeof info.title === 'string' && info.title) ? info.title : '未知曲目';
    els.trackTitle.textContent = title;
    els.trackTitle.title = title;

    var artists = '';
    if (typeof info.artistsText === 'string' && info.artistsText) artists = info.artistsText;
    else if (Array.isArray(info.artists)) artists = info.artists.join(' / ');
    els.trackArtists.textContent = artists || '未知歌手';
    els.trackArtists.title = artists;

    var album = typeof info.album === 'string' ? info.album : '';
    els.trackAlbum.textContent = album ? '专辑 · ' + album : '';
    els.trackAlbum.title = album;
    els.trackAlbum.classList.toggle('hidden', !album);

    els.durationChip.textContent = '时长 ' + formatDuration(info.durationMs);
    els.sizeChip.textContent = formatBytes(t.fileSize || url.size || 0);
    els.cachedChip.classList.toggle('hidden', !t.cached);
    els.downgradeChip.classList.toggle('hidden', !t.downgraded);

    var isFlac = String(url.type || '').toLowerCase() === 'flac';
    els.qualityBadge.textContent = qualityLabel(url);
    els.qualityBadge.className = 'quality-badge ' + (isFlac ? 'flac' : 'mp3');

    els.qualityNote.textContent = t.qualityNote || '';
    els.qualityNote.classList.toggle('hidden', !t.qualityNote);

    if (typeof info.coverUrl === 'string' && info.coverUrl) {
      els.coverImg.style.display = '';
      if (els.coverImg.getAttribute('src') !== info.coverUrl) els.coverImg.src = info.coverUrl;
    } else {
      els.coverImg.style.display = 'none';
      els.coverImg.removeAttribute('src');
    }

    var name = baseName(t.filePath);
    els.dropFileName.textContent = name || '音频文件';
    els.dropFileName.title = t.filePath || '';
    els.dropFile.title = t.filePath || '';
    els.dropFileSize.textContent = formatBytes(t.fileSize || 0);
    els.dropFile.classList.toggle('hidden', !t.filePath);
    refreshDropZone();
  }

  // ---------- drag zone ----------

  function hasDraggable() {
    return !!(state.track && state.track.filePath);
  }

  function refreshDropZone() {
    var canDrag = hasDraggable();
    els.dropZone.classList.toggle('disabled', !canDrag);
    els.dropZone.classList.toggle('dragging', state.dragging);
    els.dropZone.setAttribute('aria-disabled', canDrag ? 'false' : 'true');
    els.dropZone.title = canDrag ? '按住拖入 FL Studio 轨道或播放列表' : '解析成功后可拖拽';
    if (state.dragging) els.dropSub.textContent = '正在拖出音频文件…';
    else if (canDrag) els.dropSub.textContent = '按住文件拖入 FL Studio 轨道或播放列表';
    else els.dropSub.textContent = '解析成功后可从此处按住拖入 FL Studio 轨道或播放列表';
  }

  function setDragging(dragging) {
    state.dragging = dragging;
    refreshDropZone();
  }

  function onDropPointerDown(ev) {
    if (ev.button !== 0) return;
    if (!hasDraggable() || state.dragging) return;
    if (!bridge) {
      showBanner('error', '未连接到插件宿主');
      return;
    }
    ev.preventDefault();
    state.dragId = state.nextId++;
    setDragging(true);
    setFooter('拖拽中… 将文件拖到 FL Studio 轨道或播放列表');
    if (!send({ type: 'beginDrag', id: state.dragId, payload: { path: state.track.filePath } })) {
      state.dragId = 0;
      setDragging(false);
      showBanner('error', '发送拖拽请求失败');
      return;
    }
    clearTimeout(dragFallbackTimer);
    dragFallbackTimer = setTimeout(function () {
      if (state.dragging) setDragging(false);
    }, 300000);
  }

  function handleDragResult(msg) {
    if (!state.dragId || msg.id !== state.dragId) return;
    state.dragId = 0;
    clearTimeout(dragFallbackTimer);
    setDragging(false);
    if (msg.ok) {
      setFooter('已拖出音频文件' + (msg.effect === 1 ? ' · 复制到目标' : ''));
    } else if (msg.message && msg.message !== '拖拽已取消') {
      showBanner('error', msg.message);
      setFooter('拖拽失败');
    } else {
      setFooter('拖拽已取消');
    }
  }

  // ---------- incoming messages ----------

  function onBridgeMessage(ev) {
    var data = ev.data;
    if (typeof data === 'string') {
      try {
        data = JSON.parse(data);
      } catch (err) {
        return;
      }
    }
    if (!data || typeof data !== 'object') return;
    switch (data.type) {
      case 'settings':
        applySettings(data.payload || {}, { ack: true, layout: true });
        break;
      case 'fetchEvent':
        handleFetchEvent(data);
        break;
      case 'fetchResult':
        handleFetchResult(data);
        break;
      case 'dragResult':
        handleDragResult(data);
        break;
      default:
        settleRequest(data);
        break;
    }
  }

  // ---------- init ----------

  function init() {
    if (bridge) bridge.addEventListener('message', onBridgeMessage);

    els.parseButton.addEventListener('click', startResolve);
    els.cancelButton.addEventListener('click', function () {
      if (!state.busy) return;
      els.cancelButton.disabled = true;
      els.cancelButton.textContent = '取消中…';
      send({ type: 'cancel' });
    });
    els.linkInput.addEventListener('input', function () {
      els.clearInputButton.classList.toggle('hidden', !els.linkInput.value);
    });
    els.linkInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter' && !ev.isComposing) {
        ev.preventDefault();
        startResolve();
      }
    });
    els.clearInputButton.addEventListener('click', function () {
      els.linkInput.value = '';
      els.clearInputButton.classList.add('hidden');
      els.linkInput.focus();
    });
    els.errorClose.addEventListener('click', hideError);
    els.settingsButton.addEventListener('click', openSettings);
    els.settingsClose.addEventListener('click', closeSettings);
    els.scrim.addEventListener('click', closeSettings);
    els.saveSettings.addEventListener('click', onSaveSettings);
    els.clearCache.addEventListener('click', onClearCache);
    els.dropZone.addEventListener('pointerdown', onDropPointerDown);
    els.dropZone.addEventListener('dragstart', function (ev) {
      ev.preventDefault();
    });
    els.coverImg.addEventListener('error', function () {
      els.coverImg.style.display = 'none';
    });
    document.addEventListener('keydown', function (ev) {
      if (ev.key !== 'Escape') return;
      if (els.settingsPanel.getAttribute('aria-hidden') === 'false') closeSettings();
      else if (!els.errorBanner.classList.contains('hidden')) hideError();
    });
    window.addEventListener('resize', scheduleLayout);

    updateAuthPill();
    populateFonts([], '');
    applyFont('');
    refreshDropZone();

    if (bridge) {
      send({ type: 'ready' });
    } else {
      setFooter('未连接到插件宿主（预览模式）');
    }
  }

  init();
})();
