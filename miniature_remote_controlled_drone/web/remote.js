(function () {
  'use strict';

  var storeKey = 'unirtos_drone_remote';
  var fields = ['host', 'productKey', 'deviceName', 'deviceSecret', 'protocol'];
  var defaults = { host: '', productKey: '', deviceName: 'web_remote', deviceSecret: '', protocol: 'wss' };
  var config;
  try { config = Object.assign({}, defaults, JSON.parse(localStorage.getItem(storeKey) || '{}')); }
  catch (error) { config = Object.assign({}, defaults); }
  var client = null;
  var protocol = DroneProtocol.createState();
  var axes = { roll: 0, pitch: 0, yaw: 0, throttle: 0 };
  var lastTelemetry = 0;
  var armReady = false;
  var aircraftArmed = false;
  var lastStatus = 0;
  var lastDebugSent = -Infinity;
  var consoleDrops = 0;
  var active = true;
  var lastControlSent = 0;
  var lastControlKey = '';
  var wakeLock = null;

  /** 获取界面元素。 @param id 元素 ID */
  function element(id) { return document.getElementById(id); }
  /** 更新状态提示。 @param message 提示文字 */
  function showMessage(message) { element('message').textContent = message; }
  /** 获取网页设备的上行主题。 */
  function upTopic() { return '/' + config.productKey + '/' + config.deviceName + '/user/update'; }
  /** 获取网页设备的下行主题。 */
  function downTopic() { return '/' + config.productKey + '/' + config.deviceName + '/user/get'; }

  function appendConsole(text) {
    var output = element('consoleOut');
    output.textContent = (output.textContent + text).slice(-16000);
    output.scrollTop = output.scrollHeight;
  }

  function sendConsole(command) {
    var now = Date.now();
    if (element('consolePanel').hidden || !active || !client || !client.connected || aircraftArmed ||
        !lastStatus || now - lastStatus >= 5000) {
      showMessage('调试需要飞行器在线且已上锁');
      return;
    }
    if (now - lastDebugSent < 2000) { showMessage('请间隔两秒再发送命令'); return; }
    var frame = DroneProtocol.makeDebugFrame(protocol, command, now);
    if (!frame) { showMessage('命令无效或挑战值已过期'); return; }
    if (/^(CA|MFL|MFR|MRL|MRR|PV )/.test(frame.command) && !confirm(
      frame.command === 'CA' ? '确认已拆桨并准备按六面提示摆放？校准约需 39 秒。' :
      frame.command.indexOf('PV ') === 0 ? '确认修改参数：' + frame.command + '？' :
      '确认已拆桨并可立即切断电机供电？' + frame.command + ' 将单独驱动一个电机。')) return;
    try {
      client.publish(upTopic(), JSON.stringify(frame), { qos: 0, retain: false });
      lastDebugSent = now;
      lastControlSent = now;
      appendConsole('\n> ' + frame.command + '\n已发送，等待设备回显。\n');
      showMessage('调试命令已发送，等待设备回显');
    } catch (error) { showMessage('调试命令发送失败：' + error.message); }
  }

  /** 复位摇杆值与显示。 */
  function resetControls() {
    axes.roll = axes.pitch = axes.yaw = axes.throttle = 0;
    ['leftKnob', 'rightKnob'].forEach(function (id) { element(id).style.transform = 'translate(-50%, -50%)'; });
    updateValues();
  }

  /** 将当前摇杆值更新到界面。 */
  function updateValues() {
    ['throttle', 'yaw', 'pitch', 'roll'].forEach(function (name) {
      element(name + 'Value').textContent = Math.round(axes[name] * 100) + '%';
    });
  }

  /** 根据动作构造并发送 MQTT 控制帧。 @param action 控制动作编号 */
  function send(action) {
    if (!active || !client || !client.connected) return false;
    var frame = action === 2 || action === 3 ? DroneProtocol.makeStopFrame(protocol, action) :
      DroneProtocol.makeFrame(protocol, axes, action, Date.now());
    if (!frame) return false;
    client.publish(upTopic(), JSON.stringify(frame), { qos: 0, retain: false });
    return true;
  }

  /** 清除连接、遥测与按钮状态。 */
  function resetConnection() {
    DroneProtocol.disconnect(protocol);
    resetControls();
    lastTelemetry = 0;
    lastControlSent = 0;
    lastControlKey = '';
    armReady = false;
    aircraftArmed = false;
    lastStatus = 0;
    element('cloudDot').classList.remove('on');
    element('droneDot').classList.remove('on');
    element('armedBox').classList.remove('up');
    element('armed').textContent = '未解锁';
    element('cloudStatus').textContent = '云端未连接';
    ['arm', 'disarm', 'emergency'].forEach(function (id) { element(id).disabled = true; });
  }

  /** 创建网页设备 MQTT 连接并处理遥测消息。 */
  function connect() {
    var previousClient = client;
    client = null;
    if (previousClient) previousClient.end(true);
    resetConnection();
    if (!config.host || !config.productKey || !config.deviceName || !config.deviceSecret) return;
    if (config.protocol === 'ws' && location.protocol === 'https:') { showMessage('HTTPS 页面不能连接未加密 WS'); return; }
    var id = 'drone_web_' + Math.random().toString(36).slice(2, 10);
    var auth = AliyunSign.buildAliyunMqttAuth(config, id, String(Date.now()));
    element('cloudStatus').textContent = '云端连接中';
    var currentClient = mqtt.connect(auth.url, { clientId: auth.clientId, username: auth.username, password: auth.password,
      keepalive: 60, reconnectPeriod: 5000, connectTimeout: 10000, clean: true, protocolVersion: 4 });
    client = currentClient;
    currentClient.on('connect', function () {
      if (client !== currentClient) return;
      element('cloudDot').classList.add('on');
      element('cloudStatus').textContent = '云端已连接';
      currentClient.subscribe(downTopic(), { qos: 0 });
      showMessage('等待飞行器');
    });
    currentClient.on('close', function () {
      if (client !== currentClient) return;
      resetConnection(); showMessage('连接已断开');
    });
    currentClient.on('error', function (error) {
      if (client === currentClient) showMessage('连接错误：' + error.message);
    });
    currentClient.on('message', function (topic, data) {
      if (client !== currentClient) return;
      if (topic !== downTopic()) return;
      var value;
      try { value = JSON.parse(data.toString()); } catch (error) { return; }
      if (!value || typeof value !== 'object') return;
      if (value.event === 'console') {
        if (typeof value.text !== 'string' || value.text.length > 2048) return;
        if (Number.isInteger(value.dropped) && value.dropped > consoleDrops) {
          appendConsole('\n[设备回显有丢失，累计 ' + value.dropped + ' 条]\n');
          consoleDrops = value.dropped;
        }
        appendConsole(value.text);
        return;
      }
      if (value.event === 'challenge') {
        if (!Number.isInteger(value.challenge) || value.challenge <= 0 || value.challenge > 2147483647) return;
        DroneProtocol.setChallenge(protocol, value.challenge, Date.now());
        lastTelemetry = Date.now();
      }
      var status = DroneProtocol.readStatus(value);
      if (status) {
        lastTelemetry = Date.now();
        lastStatus = Date.now();
        aircraftArmed = status.armed;
        if (aircraftArmed && !element('consolePanel').hidden) {
          element('consolePanel').hidden = true;
          showMessage('设备已解锁，调试面板已关闭');
        }
        armReady = status.armReady;
        element('battery').innerHTML = value.battery_required === false ? '未监测' :
          (status.batteryMv !== null ? (status.batteryMv / 1000).toFixed(2) + ' <small>V</small>' : '-- <small>V</small>');
        element('mode').textContent = status.mode;
        element('armed').textContent = status.armed ? '已解锁' : '未解锁';
        element('armedBox').classList[status.armed ? 'add' : 'remove']('up');
        if (value.imu_ready === false) showMessage('IMU 未就绪或正在校准，禁止解锁');
        else if (value.outputs_ready === false) showMessage('电机输出未就绪，禁止解锁');
      }
    });
  }

  /** 绑定摇杆指针事件。 @param id 底盘元素 ID @param knobId 摇杆元素 ID @param left 是否为油门摇杆 */
  function installStick(id, knobId, left) {
    var stick = element(id);
    var knob = element(knobId);
    var pointer = null;
    /** 更新当前指针对应的摇杆值。 @param event 指针事件 */
    function move(event) {
      if (pointer !== event.pointerId) return;
      var rect = stick.getBoundingClientRect();
      var x = Math.max(-1, Math.min(1, (event.clientX - (rect.left + rect.width / 2)) / (rect.width / 2)));
      var y = Math.max(-1, Math.min(1, (event.clientY - (rect.top + rect.height / 2)) / (rect.height / 2)));
      var length = Math.sqrt(x * x + y * y);
      if (length > 1) { x /= length; y /= length; }
      knob.style.transform = 'translate(calc(-50% + ' + (x * rect.width * 0.36) + 'px), calc(-50% + ' + (y * rect.height * 0.36) + 'px))';
      if (left) { axes.yaw = Math.abs(x) <= 0.1 ? 0 : x; axes.throttle = Math.max(0, -y); }
      else { axes.roll = x; axes.pitch = -y; }
      updateValues();
    }
    stick.addEventListener('pointerdown', function (event) { if (pointer !== null) return; pointer = event.pointerId; stick.setPointerCapture(pointer); move(event); });
    stick.addEventListener('pointermove', move);
    /** 释放指针并让摇杆归中。 @param event 指针事件 */
    function release(event) {
      if (pointer !== event.pointerId) return;
      pointer = null;
      knob.style.transform = 'translate(-50%, -50%)';
      if (left) { axes.yaw = 0; axes.throttle = 0; } else { axes.roll = 0; axes.pitch = 0; }
      updateValues();
      if (event.type === 'pointercancel') { resetControls(); send(2); }
    }
    stick.addEventListener('pointerup', release);
    stick.addEventListener('pointercancel', release);
  }

  /** 切换全屏，手机端可隐藏浏览器地址栏。 */
  function toggleFullscreen() {
    var root = document.documentElement;
    var exit = document.exitFullscreen || document.webkitExitFullscreen;
    var request = root.requestFullscreen || root.webkitRequestFullscreen;
    if (document.fullscreenElement || document.webkitFullscreenElement) {
      if (exit) exit.call(document);
      return;
    }
    if (!request) { showMessage('当前浏览器不支持全屏'); return; }
    try {
      var result = request.call(root);
      if (result && result.catch) result.catch(function () { showMessage('全屏被浏览器拒绝'); });
    } catch (error) { showMessage('全屏被浏览器拒绝'); }
  }

  /** 请求屏幕常亮，避免遥控过程中息屏；不支持时静默忽略。 */
  function keepAwake() {
    if (typeof navigator === 'undefined' || !navigator.wakeLock || wakeLock) return;
    try {
      navigator.wakeLock.request('screen').then(function (lock) {
        wakeLock = lock;
        lock.addEventListener('release', function () { wakeLock = null; });
      }).catch(function () {});
    } catch (error) { /* 部分浏览器需 HTTPS，忽略 */ }
  }

  installStick('leftStick', 'leftKnob', true);
  installStick('rightStick', 'rightKnob', false);
  element('arm').addEventListener('click', function () {
    if (!element('consolePanel').hidden) return;
    showMessage(send(1) ? '解锁请求已发送' : '无法发送解锁请求');
  });
  element('disarm').addEventListener('click', function () { resetControls(); showMessage(send(2) ? '上锁请求已发送' : '无法发送上锁请求'); });
  element('emergency').addEventListener('click', function () { resetControls(); showMessage(send(3) ? '紧急停机请求已发送' : '无法发送停机请求'); });
  element('fullscreen').addEventListener('click', toggleFullscreen);
  element('consoleBtn').addEventListener('click', function () {
    if (aircraftArmed) { showMessage('请先上锁再调试'); return; }
    resetControls();
    element('consolePanel').hidden = !element('consolePanel').hidden;
    if (!element('consolePanel').hidden) element('arm').disabled = true;
  });
  element('consoleClose').addEventListener('click', function () { element('consolePanel').hidden = true; });
  element('consoleSend').addEventListener('click', function () { sendConsole(element('consoleInput').value); });
  element('consoleInput').addEventListener('keydown', function (event) {
    if (event.key === 'Enter') { event.preventDefault(); sendConsole(element('consoleInput').value); }
  });
  element('consolePanel').addEventListener('click', function (event) {
    var command = event.target.getAttribute('data-cmd');
    if (command) { element('consoleInput').value = command; sendConsole(command); }
  });
  element('settings').addEventListener('click', function () { fields.forEach(function (name) { element(name).value = config[name]; }); element('settingsDialog').showModal(); });
  element('closeSettings').addEventListener('click', function () { element('settingsDialog').close(); });
  element('settingsForm').addEventListener('submit', function (event) {
    event.preventDefault();
    fields.forEach(function (name) { config[name] = element(name).value.trim(); });
    localStorage.setItem(storeKey, JSON.stringify(config));
    element('settingsDialog').close();
    connect();
  });
  document.addEventListener('visibilitychange', function () {
    if (document.hidden) { resetControls(); send(2); active = false; DroneProtocol.disconnect(protocol); }
    else { active = true; keepAwake(); showMessage('等待飞行器'); }
  });
  // Aliyun instance limit is 5 msg/s up+down: send on stick change (>=600 ms apart) or a 1.5 s heartbeat.
  /** 按摇杆变化和心跳周期限频发送控制帧。 @param now 当前毫秒时间 */
  function sendControl(now) {
    var key = [axes.roll, axes.pitch, axes.yaw, axes.throttle].map(function (v) { return v.toFixed(2); }).join(',');
    var elapsed = now - lastControlSent;
    var changeInterval = !aircraftArmed && now - lastDebugSent < 120000 ? 1500 : 600;
    if ((key === lastControlKey || elapsed < changeInterval) && elapsed < 1500) return;
    if (send(0)) { lastControlSent = now; lastControlKey = key; }
  }

  setInterval(function () {
    var now = Date.now();
    var online = lastTelemetry > 0 && now - lastTelemetry < 5000;
    element('droneStatus').textContent = online ? '在线' : '离线';
    element('droneDot').classList[online ? 'add' : 'remove']('on');
    element('linkDetail').textContent = online ? '飞行器在线' : '等待飞行器';
    var enabled = online && client && client.connected && DroneProtocol.hasFreshChallenge(protocol, now);
    element('arm').disabled = !active || !enabled || !armReady || !element('consolePanel').hidden;
    element('consoleSend').disabled = !active || !enabled || aircraftArmed || !lastStatus || now - lastStatus >= 5000 || now - lastDebugSent < 2000;
    ['disarm', 'emergency'].forEach(function (id) { element(id).disabled = !active || !client || !client.connected; });
    if (active && online && element('consolePanel').hidden) sendControl(now);
  }, 200);
  keepAwake();
  connect();
})();