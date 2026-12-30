(function (root, factory) {
  if (typeof module !== 'undefined' && module.exports) module.exports = factory();
  else root.DroneProtocol = factory();
})(this, function () {
  'use strict';

  /** 创建挑战值和序号状态。 */
  function createState() {
    return { challenge: null, challengeTime: 0, sequence: 0, debugSequence: 0 };
  }

  /** @param state 协议状态 @param challenge 新挑战值 @param now 接收时间（毫秒） */
  function setChallenge(state, challenge, now) {
    if (!Number.isInteger(challenge) || challenge <= 0 || challenge > 2147483647 ||
        challenge === state.challenge || !Number.isFinite(now)) return false;
    state.challenge = challenge;
    state.challengeTime = now;
    state.sequence = 0;
    state.debugSequence = 0;
    return true;
  }

  /** 清除连接状态。 @param state 协议状态 */
  function disconnect(state) {
    state.challenge = null;
    state.challengeTime = 0;
    state.sequence = 0;
    state.debugSequence = 0;
  }

  /** 检查挑战值是否有效。 @param state 协议状态 @param now 当前毫秒时间 */
  function hasFreshChallenge(state, now) {
    return state.challenge !== null && Number.isFinite(now) && now >= state.challengeTime &&
      now - state.challengeTime <= 3800;
  }

  /** 生成已验证的控制帧。 @param state 协议状态 @param axes 摇杆值 @param action 动作 @param now 当前时间 */
  function makeFrame(state, axes, action, now) {
    if (!hasFreshChallenge(state, now) || !Number.isInteger(action) || action < 0 || action > 3 ||
        !axes || !Number.isFinite(axes.roll) || Math.abs(axes.roll) > 1 ||
        !Number.isFinite(axes.pitch) || Math.abs(axes.pitch) > 1 ||
        !Number.isFinite(axes.yaw) || Math.abs(axes.yaw) > 1 ||
        !Number.isFinite(axes.throttle) || axes.throttle < 0 || axes.throttle > 1 ||
        state.sequence >= 2147483647) return null;
    return { challenge: state.challenge, sequence: ++state.sequence,
      roll: axes.roll, pitch: axes.pitch, yaw: axes.yaw, throttle: axes.throttle, action: action };
  }

  function makeDebugFrame(state, command, now) {
    if (!hasFreshChallenge(state, now) || typeof command !== 'string' || state.debugSequence >= 2147483647) return null;
    command = command.trim().toUpperCase().replace(/ +/g, ' ');
    if (command.length >= 40 ||
        !/^(?:PS|PG|CA|MFL|MFR|MRL|MRR|LOG [0123]|PV [A-Z][A-Z0-9_]{0,10} [+-]?(?:\d{1,7}(?:\.\d*)?|\.\d+))$/.test(command)) return null;
    return { challenge: state.challenge, sequence: ++state.debugSequence, command: command };
  }

  /** 构造仅能停机的帧。 @param state 协议状态 @param action 上锁或急停动作 */
  function makeStopFrame(state, action) {
    if (action !== 2 && action !== 3) return null;
    return { challenge: state.challenge || 1, sequence: 1,
      roll: 0, pitch: 0, yaw: 0, throttle: 0, action: action };
  }

  /** 提取遥测与解锁条件。 @param value 设备状态对象 */
  function readStatus(value) {
    if (!value || (value.event !== 'challenge' && value.event !== 'status')) return null;
    var battery = Number.isFinite(value.battery_mv) && value.battery_mv >= 0 ? value.battery_mv : null;
    var mode = typeof value.mode === 'string' ? value.mode : '--';
    return { batteryMv: battery, mode: value.bench_mode === true ? mode + ' · 台架' : mode, armed: value.armed === true,
      armReady: (value.battery_required === false || (battery !== null && battery >= 3500)) &&
        value.imu_ready === true && value.outputs_ready === true };
  }

  return { createState: createState, setChallenge: setChallenge, disconnect: disconnect,
    hasFreshChallenge: hasFreshChallenge, makeFrame: makeFrame, makeDebugFrame: makeDebugFrame,
    makeStopFrame: makeStopFrame, readStatus: readStatus };
});