function test_mex_device()
%TEST_MEX_DEVICE  Key checks of the ysp_device and ysp_rigfile MEX functions
%   on simulated boards (ysp_device('sim_open', ...)): no hardware. Runs in
%   MATLAB and in Octave. Prints PASS with the number of checks, or stops
%   with the error of the first check that failed. Build first (run
%   build.m), then from this directory: test_mex_device.

    global YSP_DEVICE_CHECKS %#ok<GVMIS>
    YSP_DEVICE_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_device('version');
    [rv, rhv] = ysp_rigfile('version');
    fprintf('ysp_device %s (ysp/device.h %s), ysp_rigfile %s (ysp/rigfile.h %s)\n', bv, hv, rv, rhv);
    tol = 0.005;   % a stamp's error on the real clock, with the reader's wake under load

    % 'constants': only the sets the event fields need (numbers in a struct array)
    c = ysp_device('constants');
    check(isequal(sort(fieldnames(c))', sort({'Kind', 'EventType', 'EventFlag', 'Tier', 'MAX_ROLES'})), ...
          'constants: the event sets and MAX_ROLES');
    check(c.Kind.BOX == 5 && c.Kind.SYNC == 7 && c.EventType.PRESS == 1 && c.EventType.RELEASE == 2 && ...
          c.EventFlag.DEVTICKS == 16 && c.Tier.T1 == 1 && c.Tier.UNKNOWN == 0 && c.MAX_ROLES > 0, 'constants');
    expect_error('ysp_device:usage', @() ysp_device('family', 'xid'));   % gone in 2.0.0
    check(ysp_device('key_match', 'serial:16C0:0483::', 'serial:16c0:0483:A:1-1'), 'key_match');
    check(isstruct(ysp_device('list')), 'list');
    t0 = ysp_device('now');
    check(t0 > 0 && abs(ysp_device('now') - t0) < 1, 'now');

    % ---- a line board: events on the ysp_rt clock ----
    s = ysp_device('sim_open', 'line');
    h = ysp_device('open', struct('role', 'photo', 'family', 'line', 'key', 'serial:16C0:0483::', 'sim', s, ...
                                  'no_elevate', true));
    % Inf is INT64_MAX ns: ysp/device.h 0.5.0 timed out at once on it (now + INT64_MAX overflowed)
    check(ysp_device('wait_running', h, Inf), 'line: RUNNING, waited with Inf');
    check(strcmp(ysp_device('state', h), 'running'), 'state');
    info = ysp_device('info', h);
    check(strcmp(info.role, 'photo') && strcmp(info.family, 'line') && strcmp(info.kind, 'box') && ...
          info.device >= 1 && ~isfield(info, 'family_name'), 'info');
    roles = ysp_device('roles');
    check(any(strcmp(roles, 'photo')), 'roles');
    stats = ysp_device('stats', h);
    check(strncmp(stats.ident, 'ysp-line 1', 10), 'identified');
    % 2.2.0: the port as listed; a sim is not a listed port
    check(isempty(stats.port_key) && isempty(stats.serial_number) && isempty(stats.location) && isempty(stats.pin), ...
          'stats: port_key, serial_number, location, pin');
    tp = ysp_device('now') + 0.2;
    truth = [];
    for i = 0:9
        ysp_device('sim_press', s, tp + i * 0.05, 0.02, 3);
        truth = [truth, tp + i * 0.05, tp + i * 0.05 + 0.02]; %#ok<AGROW>
    end
    ev = collect(h, 20);
    check(numel(ev) == 20, 'line: 20 events, got %d', numel(ev));
    check(all([ev.type] == repmat([c.EventType.PRESS c.EventType.RELEASE], 1, 10)), 'press and release');
    check(all([ev.control] == 3) && all([ev.device] == info.device) && all([ev.kind] == c.Kind.BOX), 'fields');
    check(all(abs([ev.t] - truth) < tol), 'stamps within %g s: worst %g', tol, max(abs([ev.t] - truth)));
    check(isa(ev(1).t_ns, 'int64') && abs(double(ev(1).t_ns) / 1e9 - ev(1).t) < 1e-6, 't_ns');
    check(all(bitand([ev.flags], c.EventFlag.DEVTICKS) > 0) && all([ev.unc] >= 0), 'devticks, unc');
    names = fieldnames(ev);
    check(isequal(names', {'t', 't_ns', 'device', 'control', 'code', 'mods', 'kind', 'type', 'flags', 'stamp', ...
                           'unc', 'x', 'y', 'value', 'aux', 'ticks'}), 'event field order');
    e0 = ysp_device('poll', h);
    check(isstruct(e0) && isempty(e0) && isfield(e0, 't'), 'poll: empty struct with the fields');
    tic; e1 = ysp_device('wait', h, 0.2); w = toc;
    check(isempty(e1) && w >= 0.15 && w < 2, 'wait times out');
    ysp_device('sim_press', s, ysp_device('now') + 0.02, 0.005);
    pause(0.3);
    check(ysp_device('pending', h) == 2, 'pending');
    check(numel(ysp_device('poll', h, 1)) == 1 && ysp_device('clear', h) == 1, 'poll max, clear');
    src = ysp_device('source', h);
    check(strcmp(src.tier, 'unknown') && strcmp(src.kind, 'box') && islogical(src.partial) && ~src.partial, ...
          'source: tier unknown without a profile');
    stats = ysp_device('stats', h);
    check(strcmp(stats.state, 'running') && ~isfield(stats, 'state_name'), 'stats: state is a name');
    check(stats.events >= 22 && stats.answers > 0 && stats.fit.ready && stats.queue_dropped == 0, 'stats');
    ysp_device('pulse', h, 7, 0.002);
    lo = ysp_device('last_out', h);
    check(lo.code == 7 && iscellstr(lo.flags) && any(strcmp(lo.flags, 'device_timed')), 'line pulse is device-timed');
    expect_error('ysp_device:arg', @() ysp_device('wait', h, -1));
    expect_error('ysp_device:arg', @() ysp_device('pulse', h, 1, NaN));
    ysp_device('close', h);
    expect_error('ysp_device:handle', @() ysp_device('stats', h));

    % ---- a trigger box: outputs ----
    ts = ysp_device('sim_open', 'triggerbox');
    t = ysp_device('open', struct('role', 'trig', 'family', 'triggerbox', 'key', ysp_device('sim_key', ts), ...
                                  'sim', ts, 'pulse', 0.005));
    check(ysp_device('wait_running', t, 2), 'trig: RUNNING');
    ysp_device('pulse', t, 5, 0.002);
    lo = ysp_device('last_out', t);
    check(lo.code == 5 && any(strcmp(lo.flags, 'pulse')) && abs(lo.width - 0.002) < 1e-9 && strcmp(lo.result, 'ok'), ...
          'last_out');
    pause(0.05);
    wr = ysp_device('sim_writes', ts);
    check(numel(wr) >= 3 && isequal(wr(2).data, uint8(5)) && isequal(wr(3).data, uint8(0)), 'trig: code then 0');
    check(wr(3).t - wr(2).t > 0.0019 && wr(3).t - wr(2).t < 0.02, 'trig: host-timed width');
    ysp_device('set', t, 9);
    ysp_device('mark', t, 3, 'stimulus on');
    expect_error('ysp_device:arg', @() ysp_device('set', t, 256));

    % ---- a response rule ----
    % ---- enums are names; numbers are refused ----
    expect_error('ysp_device:arg', @() ysp_device('sim_open', 2));
    expect_error('ysp_device:arg', @() ysp_device('sim_open', 'nofamily'));
    expect_error('ysp_device:arg', @() ysp_device('open', struct('role', 'x', 'family', 4, 'key', 'k')));
    expect_error('ysp_device:arg', @() ysp_device('open', struct('role', 'x', 'family', 'triggerbox', 'key', 'k', ...
                                                              'kind', 5)));
    expect_error('ysp_device:arg', @() ysp_device('open', struct('role', 'x', 'family', 'triggerbox', 'key', 'k', ...
                                                              'kind', 'keyboard')));   % leave kind out instead
    expect_error('ysp_device:arg', @() ysp_device('rule_open', t, struct('kind', 5, 'code', 1)));
    expect_error('ysp_device:arg', @() ysp_device('rule_open', t, struct('kind', 'line', 'code', 1)));
    kt = ysp_device('open', struct('role', 'kt', 'family', 'TriggerBox', 'key', ysp_device('sim_key', ts), ...
                                   'sim', ts, 'kind', 'user'));
    ki = ysp_device('info', kt);
    check(strcmp(ki.family, 'triggerbox') && strcmp(ki.kind, 'user'), 'names match without case');
    ysp_device('close', kt);
    % the caller's kinds 9 to 15 are 'user+1' to 'user+7', in and out
    for bad = {'user+0', 'user+8', 'user+04', 'user4', 12}
        expect_error('ysp_device:arg', @() ysp_device('rule_open', t, struct('kind', bad{1}, 'code', 1)));
    end
    ur = ysp_device('rule_open', t, struct('kind', 'user+4', 'control', 2, 'code', 104));
    us = ysp_device('sim_open', 'line', struct('key', 'serial:16C0:0483:USERBOX:1-8'));
    ub = ysp_device('open', struct('role', 'ubox', 'family', 'line', 'key', 'serial:16C0:0483:USERBOX:', ...
                                   'sim', us, 'kind', 'USER+4', 'rule', ur));
    check(ysp_device('wait_running', ub, 3), 'user kind box: RUNNING');
    ui = ysp_device('info', ub);
    usrc = ysp_device('source', ub);
    check(strcmp(ui.kind, 'user+4') && strcmp(usrc.kind, 'user+4'), 'info and source: kind ''user+4'' (%s)', ui.kind);
    ysp_device('rule_arm', ur, ysp_device('now'), Inf);
    ysp_device('sim_press', us, ysp_device('now') + 0.05, 0.02, 2);
    uev = collect(ub, 2);
    check(numel(uev) == 2 && all([uev.kind] == c.Kind.USER + 4), 'events: kind a number, USER + 4');
    pause(0.05);
    urf = ysp_device('rule_fires', ur);
    check(numel(urf) == 1 && strcmp(urf(1).kind, 'user+4') && urf(1).code == 104, 'rule fires: kind ''user+4''');
    ysp_device('close', ub);
    ysp_device('rule_close', ur);
    ysp_device('sim_close', us);

    r = ysp_device('rule_open', t, struct('kind', {'box', 'box'}, 'control', {1, 2}, 'code', {101, 102}));
    bs = ysp_device('sim_open', 'line', struct('key', 'serial:16C0:0483:RULEBOX:1-9'));
    b = ysp_device('open', struct('role', 'resp', 'family', 'line', 'key', 'serial:16C0:0483:RULEBOX:', ...
                                  'sim', bs, 'rule', r));
    check(ysp_device('wait_running', b, 3), 'box: RUNNING');
    now = ysp_device('now');
    ysp_device('rule_arm', r, now, Inf);
    ysp_device('sim_press', bs, now + 0.1, 0.03, 2);
    ev = collect(b, 2);
    check(numel(ev) == 2, 'rule: 2 events');
    pause(0.05);
    ri = ysp_device('rule_info', r);
    check(ri.fired == 1 && ri.code == 102 && ri.choice == 2 && abs(ri.t_event - ev(1).t) < 1e-6 && ...
          strcmp(ri.result, 'ok'), 'rule fired');
    rf = ysp_device('rule_fires', r);
    check(numel(rf) == 1 && rf(1).code == 102 && strcmp(rf(1).kind, 'box') && strcmp(rf(1).result, 'ok'), 'rule fires');
    wr = ysp_device('sim_writes', ts);
    check(any(arrayfun(@(x) isequal(x.data, uint8(102)), wr)), 'the rule wrote the code');
    expect_error('ysp_device:order', @() ysp_device('close', t));
    expect_error('ysp_device:order', @() ysp_device('rule_close', r));
    expect_error('ysp_device:order', @() ysp_device('sim_close', bs));
    ysp_device('close', b);
    ysp_device('rule_close', r);
    ysp_device('close', t);
    wr = ysp_device('sim_writes', ts);
    check(isequal(wr(end).data, uint8(255)), 'close byte 0xFF');
    ysp_device('sim_close', ts);
    ysp_device('sim_close', bs);
    ysp_device('sim_close', s);

    % ---- a wrong device fails; a key that matches nothing times out ----
    ws = ysp_device('sim_open', 'line', struct('identify', false));
    wh = ysp_device('open', struct('role', 'w', 'family', 'line', 'key', ysp_device('sim_key', ws), 'sim', ws));
    expect_error('ysp_device:failed', @() ysp_device('wait_running', wh, 5));
    ysp_device('close', wh);
    kh = ysp_device('open', struct('role', 'k', 'family', 'line', 'key', 'serial:16C0:0483:OTHER:', 'sim', ws));
    check(~ysp_device('wait_running', kh, 0.2), 'no match: timeout');
    expect_error('ysp_device:state', @() ysp_device('pulse', kh, 1, 0.002));
    ysp_device('close', kh);
    ysp_device('sim_close', ws);
    expect_error('ysp_device:arg', @() ysp_device('open', struct('role', 'x', 'family', 'line', 'key', 'k', 'bogus', 1)));
    expect_error('ysp_device:open', @() ysp_device('open', struct('role', 'x', 'family', 'line', 'key', 'COM1')));

    % ---- the rig profile ----
    p = ysp_rigfile('new', 'booth-2');
    ysp_rigfile('bind', p, 'resp', 'line', 'serial:16C0:0483:B1:');
    ysp_rigfile('bind', p, 'trig', 'triggerbox', 'serial:0403:6001:TB0123:');
    ysp_rigfile('set_view', p, 570, 518.4, 1920);
    pi_ = ysp_rigfile('info', p);
    check(strcmp(pi_.rig, 'booth-2') && numel(pi_.roles) == 2 && abs(pi_.ppd - 36.8496) < 1e-4 && ...
          numel(pi_.hash) == 64, 'profile info');
    check(isempty(pi_.signals), 'no signals');
    sp = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-11-16T00:00:00Z", "roles": {}, ' ...
        '"signals": {"left": {"adapter": "raw_mouse", "device": "click", "per_count": [0.0078125, -0.0078125], ' ...
        '"units": "display_cm", "late_s": 0.004, "bounds": {"lo": [-20, -15], "hi": [20, 15.5]}}}}']);
    si = ysp_rigfile('info', sp);
    check(numel(si.signals) == 1 && strcmp(si.signals(1).name, 'left') && strcmp(si.signals(1).adapter, 'raw_mouse') && ...
          strcmp(si.signals(1).units, 'display_cm') && isequal(si.signals(1).per_count, [0.0078125, -0.0078125]) && ...
          strcmp(si.signals(1).device, 'click') && isequal(si.signals(1).lo, [-20, -15]) && ...
          isequal(si.signals(1).hi, [20, 15.5]) && abs(si.signals(1).late - 0.004) < 1e-12, 'signals (1.1.0)');
    ysp_rigfile('close', sp);
    text = ysp_rigfile('text', p);
    q = ysp_rigfile('parse', text);
    check(strcmp(ysp_rigfile('hash', q), pi_.hash), 'parse round trip keeps the hash');
    d = ysp_rigfile('desc', p, 'resp');
    check(strcmp(d.role, 'resp') && ~isfield(d, 'pulse'), 'desc');
    expect_error('ysp_rigfile:missing', @() ysp_rigfile('desc', p, 'nope'));
    ysp_rigfile('bind', p, 'eeg', 'lsl', 'lsl:EEG:EEG:abc:host');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('desc', p, 'eeg'));
    % eye tracker and VPixx roles (ysp_rigfile 1.2.0): read only, opened by ysp_eye and ysp_dpx
    ep = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-12-13T00:00:00Z", "roles": {' ...
        '"gaze": {"family": "eyelink", "key": "eyelink:100.1.1.7", "options": {"clock": "sdk", "max_width_s": 0.002}}, ' ...
        '"core": {"family": "pupil_core", "key": "pupil_core:[2001:db8::1]:50020"}, ' ...
        '"io": {"family": "dpx", "key": "dpx:", "pulse_s": 0.001, "options": {"din": {"box": 255, "sync": 256, ' ...
        '"active_low": 0}, "pixel_mode": "rgb", "rear": true, "buttons": {"1": "left"}}}}}']);
    ei = ysp_rigfile('info', ep);
    g = ei.roles(strcmp({ei.roles.name}, 'gaze'));
    check(strcmp(g.family, 'eyelink') && strcmp(g.eye.host, '100.1.1.7') && g.eye.port == 0 && ...
          isempty(g.eye.serial) && strcmp(g.eye.clock, 'sdk') && abs(g.eye.max_width - 0.002) < 1e-12 && ~g.eye.tcp && isempty(g.dpx), 'eyelink role');
    cr = ysp_rigfile('role', ep, 'core');
    check(strcmp(cr.eye.host, '2001:db8::1') && cr.eye.port == 50020 && isempty(cr.eye.max_width), 'pupil_core role');
    io = ysp_rigfile('role', ep, 'io');
    check(isempty(io.eye) && io.dpx.din.box == 255 && io.dpx.din.sync == 256 && strcmp(io.dpx.pixel_mode, 'rgb') && ...
          io.dpx.rear && ~io.dpx.ceiling && isempty(io.dpx.model) && abs(io.pulse - 0.001) < 1e-12, 'dpx role');
    % 'desc' of an eye or dpx role is ysp_eye's or ysp_dpx's open struct (2.0.0; test_mex_rigfile.m opens them)
    check(strcmp(getfield(ysp_rigfile('desc', ep, 'gaze'), 'backend'), 'eyelink'), 'desc: eye role');
    check(strcmp(getfield(ysp_rigfile('desc', ep, 'io'), 'key'), 'dpx:'), 'desc: dpx role');
    ysp_rigfile('bind', ep, 'neon', 'pupil_neon', 'pupil_neon:192.168.1.20:8080');
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', ep, 'x', 'eyelink', 'eyelink:tracker.lab'));
    % their options (ysp_rigfile 1.2.0, 'set_option'): the file's checks, nothing changed on a refusal
    h0 = ysp_rigfile('hash', ep);
    ysp_rigfile('set_option', ep, 'gaze', 'clock', 'bracket');
    ysp_rigfile('set_option', ep, 'gaze', 'max_width_s', []);
    ysp_rigfile('set_option', ep, 'neon', 'tcp', true);
    ysp_rigfile('set_option', ep, 'io', 'din', struct('box', 1, 'sync', 2, 'active_low', 0));
    ysp_rigfile('set_option', ep, 'io', 'pixel_mode', 'b');
    ysp_rigfile('set_option', ep, 'io', 'model', 'VIEWPixx');
    ysp_rigfile('set_option', ep, 'io', 'buttons', '{"16": "blue"}');
    g = ysp_rigfile('role', ep, 'gaze');
    io = ysp_rigfile('role', ep, 'io');
    ne = ysp_rigfile('role', ep, 'neon');
    check(strcmp(g.eye.clock, 'bracket') && isempty(g.eye.max_width) && ne.eye.tcp && io.dpx.din.box == 1 && ...
          io.dpx.din.sync == 2 && strcmp(io.dpx.pixel_mode, 'b') && strcmp(io.dpx.model, 'viewpixx'), 'set_option');
    h1 = ysp_rigfile('hash', ep);
    check(~strcmp(h1, h0), 'set_option changes the hash');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'neon', 'clock', 'sdk'));
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'io', 'din', struct('box', 3, 'sync', 2, 'active_low', 0)));
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'io', 'rear', 1));
    expect_error('ysp_rigfile:missing', @() ysp_rigfile('set_option', ep, 'nope', 'tcp', true));
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'io', 'bogus', []));   % a name the family lacks: refused for a removal too
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'neon', 'clock', []));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_option', ep, 'io', 'pixel mode', 'b'));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_option', ep, 'io', 'rear', {true}));
    check(strcmp(ysp_rigfile('hash', ep), h1), 'a refused set_option changes nothing');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", ' ...
        '"written": "2026-12-13T00:00:00Z", "roles": {"io": {"family": "dpx", "key": "dpx:", "pulse_s": 5}}}']));
    ysp_rigfile('close', ep);
    expect_error('ysp_rigfile:json', @() ysp_rigfile('parse', '{'));
    % ysp_device 2.0.0 and ysp_rigfile 2.0.0 both take and give names: the
    % desc and info round trips need no conversion
    check(strcmp(d.family, 'line'), 'desc: family a name');
    rs = ysp_device('sim_open', 'line', struct('key', 'serial:16C0:0483:B1:1-1'));
    d.sim = rs;
    rh = ysp_device('open', d);
    check(ysp_device('wait_running', rh, 3), 'a role from the profile: RUNNING');
    src = ysp_rigfile('source', p, ysp_device('info', rh));
    check(~isempty(src.note) && strcmp(src.kind, 'box'), 'source: no loopback, no tier');
    ysp_device('close', rh);
    ysp_device('sim_close', rs);
    d.kind = 'user+4';
    rs = ysp_device('sim_open', 'line', struct('key', 'serial:16C0:0483:B1:1-1'));
    d.sim = rs;
    rh = ysp_device('open', d);
    src = ysp_rigfile('source', p, ysp_device('info', rh));
    check(strcmp(src.kind, 'user+4'), 'rigfile source of a device of kind ''user+4'' (%s)', src.kind);
    ysp_device('close', rh);
    ysp_device('sim_close', rs);
    src = ysp_rigfile('source', p, 'resp');
    check(strcmp(src.tier, 'unknown'), 'source by role');
    f = [tempname() '.json'];
    ysp_rigfile('save_file', p, f);
    l = ysp_rigfile('load_file', f);
    li = ysp_rigfile('info', l);
    check(strcmp(li.hash, ysp_rigfile('hash', p)) && isempty(li.notes), 'save_file and load_file');
    delete(f);
    check(ysp_rigfile('remove', p, 'eeg') && ~ysp_rigfile('remove', p, 'eeg'), 'remove');
    ysp_rigfile('close', p);
    ysp_rigfile('close', q);
    ysp_rigfile('close', l);
    expect_error('ysp_rigfile:handle', @() ysp_rigfile('info', p));

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_device": {');
    if isempty(k0)
        disp('skip: functionSignatures.json has no ysp_device entry');
    else
        ent = entry(txt, k0(1));
        tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
        cmds = {};
        for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
        check(numel(cmds) == 38 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
        for i = 1:numel(cmds)
            try
                ysp_device(cmds{i});
            catch e
                check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
            end
        end
        % the family choices are the table's names: the MEX's own refusal lists them
        fam = regexp(ent, '"name": "family",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', ...
                     'tokens', 'once');
        try, ysp_device('sim_open', 'x'); catch e, msg = e.message; end
        check(isequal(choices(fam{1}), choices(msg(strfind(msg, 'one of'):end))), 'signatures: family choices (%s)', msg);
    end

    % ---- clear mex closes what is left, in order ----
    os = ysp_device('sim_open', 'triggerbox');
    o = ysp_device('open', struct('role', 'gc_out', 'family', 'triggerbox', 'key', ysp_device('sim_key', os), 'sim', os));
    ysp_device('wait_running', o, 2);
    gr = ysp_device('rule_open', o, struct('code', 1));
    gs = ysp_device('sim_open', 'line');
    ysp_device('open', struct('role', 'gc_box', 'family', 'line', 'key', ysp_device('sim_key', gs), 'sim', gs, 'rule', gr));
    clear ysp_device
    check(true, 'clear mex with a box, a rule and an output open');

    fprintf('PASS (%d checks)\n', YSP_DEVICE_CHECKS);
end

function c = choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = entry(txt, k)
    % the text of the JSON object that starts at the first brace after k
    b = k - 1 + strfind(txt(k:end), '{');
    b = b(1);
    depth = 0;
    for i = b:numel(txt)
        if txt(i) == '{', depth = depth + 1; elseif txt(i) == '}', depth = depth - 1; end
        if depth == 0, break; end
    end
    ent = txt(b:i);
end

function ev = collect(h, n)
    ev = ysp_device('poll', h);
    t = tic;
    while numel(ev) < n && toc(t) < 5
        ev = [ev, ysp_device('wait', h, 0.2)]; %#ok<AGROW>
    end
end

function check(cond, msg, varargin)
    global YSP_DEVICE_CHECKS %#ok<GVMIS>
    YSP_DEVICE_CHECKS = YSP_DEVICE_CHECKS + 1;
    if ~cond
        error('test_mex_device:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_DEVICE_CHECKS %#ok<GVMIS>
    YSP_DEVICE_CHECKS = YSP_DEVICE_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_device:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_device:fail', 'FAIL: expected %s, nothing was raised', id);
end
