function test_mex_rigfile()
%TEST_MEX_RIGFILE  Key checks of the ysp_rigfile MEX function: names in and
%   out (one spelling, numbers refused), and the round trips of a role's
%   'desc' into ysp_device('open'), ysp_eye('open') and ysp_dpx('open')
%   with no conversion. The round trips run on the simulated devices
%   (ysp_device's sims, ysp_eye's fake libeyelink_core, ysp_dpx's simulated
%   system) and skip a MEX file that is not built. test_mex_device.m has
%   the rest of the profile checks.
%   Runs in MATLAB and in Octave. Prints PASS with the number of checks, or
%   stops with the error of the first check that failed. Build first (run
%   build.m), then from this directory: test_mex_rigfile.

    global YSP_RIGFILE_CHECKS %#ok<GVMIS>
    YSP_RIGFILE_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_rigfile('version');
    fprintf('ysp_rigfile %s (ysp/rigfile.h %s)\n', bv, hv);
    check(strcmp(bv, '3.2.0'), 'version');

    % ---- names in ----
    p = ysp_rigfile('new', 'booth-2');
    ysp_rigfile('bind', p, 'resp', 'line', 'serial:16C0:0483:B1:');
    ysp_rigfile('bind', p, 'trig', 'TriggerBox', 'serial:0403:6001:TB0123:');   % without case, as every name
    ysp_rigfile('bind', p, 'eeg', 'lsl', 'lsl:EEG:EEG:abc:host');
    % an lsl key's fields, %XX decoded: one quote is fine, both or a control byte not (2.4.1, ysp/rigfile.h v0.10.0)
    ysp_rigfile('bind', p, 'x', 'lsl', 'lsl:o%27brien');
    r = ysp_rigfile('role', p, 'x');
    check(strcmp(r.key, 'lsl:o%27brien'), 'an lsl key with an escaped quote');
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'lsl', 'lsl:%27%22'));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'lsl', 'lsl:a%0Ab'));
    % a quote binds in every key the load takes (2.4.2, ysp/rigfile.h v0.10.1)
    ok = {'line', 'serial:0403:6001:it''s:'; 'line', 'serial:0403:6001:it%27s:'; 'dpx', 'dpx:DP3''1'; ...
          'webcam', 'webcam:Bob''s Camera'; 'webcam', 'webcam:Bob%27s Camera'};
    for i = 1:size(ok, 1)
        ysp_rigfile('bind', p, 'x', ok{i, 1}, ok{i, 2});
        r = ysp_rigfile('role', p, 'x');
        check(strcmp(r.key, ok{i, 2}), 'a key with a quote: %s', ok{i, 2});
    end
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'eyelink', 'eyelink:100.1.1.1'''));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'pupil_core', 'pupil_core:bob%27s:50020'));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'line', ['serial:0403:6001:a' char(10) 'b:']));
    ysp_rigfile('remove', p, 'x');
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 4, 'serial:0403:6001:TB0123:'));   % a number
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 65, 'eyelink:100.1.1.1'));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', 'nofamily', 'serial:1:2::'));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('bind', p, 'x', {'line'}, 'serial:1:2::'));
    try
        ysp_rigfile('bind', p, 'x', 4, 'k');
    catch e
        check(~isempty(strfind(e.message, '''triggerbox''')) && ~isempty(strfind(e.message, '''dpx''')), ...
              'the refusal lists both tables: %s', e.message); %#ok<STREMP>
    end
    expect_error('ysp_rigfile:usage', @() ysp_rigfile('check_name', 1));   % the *_name twin is gone

    % ---- names out ----
    r = ysp_rigfile('role', p, 'trig');
    check(strcmp(r.family, 'triggerbox') && ~isfield(r, 'family_id'), 'role family: a name, no family_id');
    r = ysp_rigfile('role', p, 'eeg');
    check(strcmp(r.family, 'lsl') && isempty(r.eye) && isempty(r.dpx), 'role family lsl');
    d = ysp_rigfile('desc', p, 'trig');
    check(strcmp(d.family, 'triggerbox') && strcmp(d.role, 'trig') && ~isfield(d, 'pulse'), 'desc: family a name');
    src = ysp_rigfile('source', p, 'resp');
    check(strcmp(src.tier, 'unknown') && ischar(src.kind) && islogical(src.partial) && ~src.partial, ...
          'source: tier and kind names, partial logical');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('desc', p, 'eeg'));   % lsl: ysp/net.h
    expect_error('ysp_rigfile:missing', @() ysp_rigfile('desc', p, 'nope'));
    sp = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-11-16T00:00:00Z", "roles": {' ...
        '"trig": {"family": "triggerbox", "key": "serial:0403:6001:TB0123:", "latency": {"n": 200, "p5_s": 0.0002, ' ...
        '"median_s": 0.0005, "p95_s": 0.0009, "max_s": 0.002, "date": "2026-10-09T13:58:12Z", "sha256": "' repmat('0', 1, 64) '"}}}, ' ...
        '"signals": {"left": {"adapter": "raw_mouse", "device": "click", "per_count": [0.0078125, -0.0078125], ' ...
        '"units": "display_cm"}}}']);
    si = ysp_rigfile('info', sp);
    t = si.roles(1);
    check(strcmp(t.latency.check, 'not_run') && ~isfield(t.latency, 'check_name'), 'check: a name, no check_name');
    check(strcmp(si.signals(1).adapter, 'raw_mouse') && strcmp(si.signals(1).units, 'display_cm') && ...
          strcmp(si.signals(1).device, 'click') && isempty(si.signals(1).tracker) && isempty(si.signals(1).eye), 'signals: names');
    ysp_rigfile('close', sp);
    % rigfile.h v0.12.0: an eye signal reads an eye tracker role
    gp = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-12-16T00:00:00Z", "roles": {' ...
        '"tracker": {"family": "mouse", "key": "mouse:"}}, "signals": {"gaze": {"adapter": "eye", "role": "tracker", ' ...
        '"eye": "both", "units": "display_px", "late_s": 0.004}}}']);
    gi = ysp_rigfile('info', gp);
    g1 = gi.signals(1);
    check(strcmp(g1.adapter, 'eye') && strcmp(g1.tracker, 'tracker') && strcmp(g1.eye, 'both') && ...
          strcmp(g1.units, 'display_px') && isempty(g1.per_count) && isempty(g1.device) && abs(g1.late - 0.004) < 1e-12, ...
          'signals: an eye signal');
    % the role it reads: not removed, not bound to a box (3.1.0's message)
    check(~ysp_rigfile('remove', gp, 'tracker'), 'remove: a role an eye signal reads stays');
    try
        ysp_rigfile('bind', gp, 'tracker', 'xid', 'serial:0403:6001:FT4ABC13:');
        check(false, 'bind: a role an eye signal reads, to a box');
    catch e
        check(strcmp(e.identifier, 'ysp_rigfile:format') && ~isempty(strfind(e.message, 'an eye signal reads the role')), ...
              ['bind: an eye signal reads the role: ' e.message]);
    end
    ysp_rigfile('close', gp);

    % ---- eye tracker and VPixx roles: ysp_eye's and ysp_dpx's names ----
    ep = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-12-13T00:00:00Z", "roles": {' ...
        '"gaze": {"family": "eyelink", "key": "eyelink:100.1.1.7", "options": {"clock": "sdk", "max_width_s": 0.002}}, ' ...
        '"neon": {"family": "pupil_neon", "key": "pupil_neon:192.168.1.20:8080/MOD-7", "options": {"tcp": true}}, ' ...
        '"io": {"family": "dpx", "key": "dpx:", "pulse_s": 0.001, "options": {"model": "VIEWPixx", ' ...
        '"din": {"box": 255, "sync": 256, "active_low": 0}, "debounce": true, "pixel_mode": "gb", "ceiling": true}}}}']);
    g = ysp_rigfile('role', ep, 'gaze');
    check(strcmp(g.family, 'eyelink') && strcmp(g.eye.clock, 'sdk') && isempty(g.dpx), 'eye role: clock a name');
    io = ysp_rigfile('role', ep, 'io');
    check(strcmp(io.family, 'dpx') && strcmp(io.dpx.model, 'viewpixx') && strcmp(io.dpx.pixel_mode, 'gb') && ...
          io.dpx.ceiling && ~io.dpx.rear, 'dpx role: model and pixel_mode ysp_dpx''s names');
    ge = ysp_rigfile('desc', ep, 'gaze');
    check(isequal(sort(fieldnames(ge))', sort({'backend', 'address', 'port', 'role', 'clock', 'neon_tcp', 'max_width'})) && ...
          strcmp(ge.backend, 'eyelink') && strcmp(ge.address, '100.1.1.7') && strcmp(ge.clock, 'sdk') && ...
          abs(ge.max_width - 0.002) < 1e-12 && ~ge.neon_tcp, 'desc: an eye role is ysp_eye(''open'')''s struct');
    ne = ysp_rigfile('desc', ep, 'neon');
    check(strcmp(ne.backend, 'pupil_neon') && ne.port == 8080 && strcmp(ne.serial, 'MOD-7') && ne.neon_tcp && ...
          ~isfield(ne, 'max_width'), 'desc: neon');
    % ---- an EyeLink role's edf option (2.4.0, ysp/rigfile.h v0.9.0) ----
    h0 = ysp_rigfile('hash', ep);
    nr = ysp_rigfile('role', ep, 'neon');
    check(g.eye.edf && nr.eye.edf, 'edf: true by default');
    ysp_rigfile('set_option', ep, 'gaze', 'edf', false);
    g = ysp_rigfile('role', ep, 'gaze');
    check(~g.eye.edf && ~isempty(strfind(ysp_rigfile('text', ep), '"edf": false')) && ~strcmp(ysp_rigfile('hash', ep), h0), ...
          'edf: false set, written, a new hash');
    gd = ysp_rigfile('desc', ep, 'gaze');
    check(~isfield(gd, 'edf'), 'edf: not in the desc');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'neon', 'edf', false));
    ysp_rigfile('set_option', ep, 'gaze', 'edf', []);
    g = ysp_rigfile('role', ep, 'gaze');
    check(g.eye.edf && strcmp(ysp_rigfile('hash', ep), h0), 'edf: removed, the old hash');
    % ---- commands and restore lists (2.5.0, ysp/rigfile.h v0.11.0) ----
    check(iscell(g.eye.commands) && isempty(g.eye.commands) && iscell(nr.eye.restore) && isempty(nr.eye.restore), ...
          'lists: empty cells when not stated');
    ysp_rigfile('set_option', ep, 'gaze', 'commands', {'calibration_type = HV5', 'sample_rate = 500'});
    ysp_rigfile('set_option', ep, 'gaze', 'restore', '["sample_rate"]');
    g = ysp_rigfile('role', ep, 'gaze');
    check(isequal(g.eye.commands, {'calibration_type = HV5', 'sample_rate = 500'}) && isequal(g.eye.restore, {'sample_rate'}) && ...
          ~isempty(strfind(ysp_rigfile('text', ep), '"restore": ["sample_rate"]')) && ~strcmp(ysp_rigfile('hash', ep), h0), ...
          'lists: set from a cell and from JSON, read as cell rows, a new hash');
    gd = ysp_rigfile('desc', ep, 'gaze');
    check(isequal(gd.commands, g.eye.commands) && isequal(gd.eyelink_restore, {'sample_rate'}), 'lists: in the desc');
    nd = ysp_rigfile('desc', ep, 'neon');
    check(~isfield(nd, 'commands') && ~isfield(nd, 'eyelink_restore'), 'lists: not in a desc without them');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'neon', 'commands', {'x'}));
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'gaze', 'restore', {'sample rate'}));
    expect_error('ysp_rigfile:format', @() ysp_rigfile('set_option', ep, 'gaze', 'commands', {}));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_option', ep, 'gaze', 'commands', {1}));
    if exist('ysp_eye', 'file') == 3
        % ysp_eye takes the desc's cells as they are (the fake library)
        gd.fake = true;
        gd.no_elevate = true;
        gh = ysp_eye('open', gd);
        check(ysp_eye('wait_running', gh, 3), 'ysp_eye: the role with lists RUNNING: %s', ysp_eye('error', gh));
        [~, names] = ysp_eye('eyelink_saved', gh);
        check(isequal(names, {'sample_rate'}), 'ysp_eye: the restore list saved');
        ysp_eye('close', gh);
    end
    ysp_rigfile('set_option', ep, 'gaze', 'commands', []);
    ysp_rigfile('set_option', ep, 'gaze', 'restore', []);
    check(strcmp(ysp_rigfile('hash', ep), h0), 'lists: removed, the old hash');
    % ---- mouse and webcam roles (2.2.0) ----
    mp = ysp_rigfile('parse', ['{"format": "ysp-rig 1", "rig": "r", "written": "2026-12-14T00:00:00Z", "roles": {' ...
        '"emu": {"family": "mouse", "key": "mouse:"}, ' ...
        '"cam": {"family": "webcam", "key": "webcam:USB Camera/2", "options": {"camera_size": [1280, 720], ' ...
        '"cpus": [2, 5, 64], "threads": 3, "workers": 1}}}}']);
    mr = ysp_rigfile('role', mp, 'emu');
    check(strcmp(mr.family, 'mouse') && isempty(mr.eye.camera_size) && isempty(mr.eye.cpus) && ...
          isempty(mr.eye.workers), 'mouse role: eye struct, no webcam options');
    cr = ysp_rigfile('role', mp, 'cam');
    check(strcmp(cr.family, 'webcam') && strcmp(cr.eye.camera, 'USB Camera/2') && ...
          isequal(cr.eye.camera_size, [1280 720]) && isequal(cr.eye.cpus, [2 5 64]) && cr.eye.threads == 3 && ...
          cr.eye.workers == 1, 'webcam role: camera and options');
    me = ysp_rigfile('desc', mp, 'emu');
    check(strcmp(me.backend, 'mouse') && ~isfield(me, 'address'), 'desc: mouse, no address');
    ce = ysp_rigfile('desc', mp, 'cam');   % 2.3.0: the webcam's cam struct holds what the rig names
    check(strcmp(ce.backend, 'webcam') && ~isfield(ce, 'address') && ...
          isequal(sort(fieldnames(ce.cam))', sort({'max_w', 'max_h', 'threads', 'workers', 'cpus'})) && ...
          ce.cam.max_w == 1280 && ce.cam.max_h == 720 && ce.cam.threads == 3 && ce.cam.workers == 1 && ...
          isequal(ce.cam.cpus, [2 5 64]), 'desc: webcam, its cam struct');
    expect_error('ysp_rigfile:format', @() ysp_rigfile('parse', strrep(ysp_rigfile('text', mp), '"workers": 1', '"workers": 3')));
    if exist('ysp_eye', 'file') == 3
        mh = ysp_eye('open', me);
        check(ysp_eye('wait_running', mh, 3), 'ysp_eye: a mouse role RUNNING: %s', ysp_eye('error', mh));
        ysp_eye('close', mh);
        % ysp_eye takes every field: the open gets as far as loading the runtime
        ce.cam.model_dir = tempname();
        mkdir(ce.cam.model_dir);
        ce.screen = [1920 1080];
        ce.lib_path = fullfile(tempdir, 'no', 'such', 'libonnxruntime.so');
        ce.no_elevate = true;
        try
            ch = ysp_eye('open', ce);
            ysp_eye('close', ch);
            check(false, 'ysp_eye: a webcam role opened without a runtime');
        catch e
            check(~isempty(strfind(e.message, 'ONNX Runtime')), 'ysp_eye: a webcam role: %s', e.message); %#ok<STREMP>
        end
        rmdir(ce.cam.model_dir);
    end
    ysp_rigfile('close', mp);
    de = ysp_rigfile('desc', ep, 'io');
    check(isequal(sort(fieldnames(de))', sort({'role', 'key', 'debounce', 'box_bits', 'sync_bits', 'active_low'})) && ...
          strcmp(de.key, 'dpx:') && de.debounce && de.box_bits == 255 && de.sync_bits == 256, ...
          'desc: a dpx role is ysp_dpx(''open'')''s struct');

    % ---- round trips: desc straight into the MEX file that opens the role ----
    if exist('ysp_device', 'file') == 3
        rs = ysp_device('sim_open', 'line', struct('key', 'serial:16C0:0483:B1:1-1'));
        dd = ysp_rigfile('desc', p, 'resp');
        dd.sim = rs;
        rh = ysp_device('open', dd);
        check(ysp_device('wait_running', rh, 3), 'ysp_device: a role from the profile RUNNING');
        src = ysp_rigfile('source', p, ysp_device('info', rh));
        check(strcmp(src.tier, 'unknown') && strcmp(src.kind, 'box') && ~isempty(src.note), ...
              'source of ysp_device(''info''): names in and out');
        ysp_device('close', rh);
        ysp_device('sim_close', rs);
    else
        disp('skip: ysp_device is not built');
    end
    % a caller's kind (9 to 15) is 'user+1' to 'user+7', in and out (2.1.0)
    src = ysp_rigfile('source', p, struct('role', 'resp', 'family', 'line', 'kind', 'user+4', 'device', 1));
    check(strcmp(src.kind, 'user+4'), 'source: kind ''user+4'' in and out (%s)', src.kind);
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('source', p, struct('role', 'resp', 'family', 'line', ...
                                                                       'kind', 'user+8', 'device', 1)));
    if exist('ysp_eye', 'file') == 3
        ysp_eye('fake_reset');
        ge.fake = true;
        eh = ysp_eye('open', ge);
        check(ysp_eye('wait_running', eh, 3), 'ysp_eye: an eye role from the profile RUNNING: %s', ysp_eye('error', eh));
        ysp_eye('close', eh);
    else
        disp('skip: ysp_eye is not built');
    end
    if exist('ysp_dpx', 'file') == 3
        % GB needs VIEWPixx firmware 48 or later; ceiling, a PROPixx
        ysp_dpx('sim_reset', struct('models', {{'viewpixx', 'propixx'}}, 'firmware', struct('viewpixx', 48)));
        de.lib = '@sim';
        xh = ysp_dpx('open', de);
        id = ysp_dpx('identity', xh);
        check(strcmp(id.model, io.dpx.model), 'ysp_dpx: the role''s model is the identity''s name');
        ysp_dpx('pixel_mode', xh, io.dpx.pixel_mode);
        ysp_dpx('orient', xh, io.dpx.rear, io.dpx.ceiling);
        check(true, 'ysp_dpx: pixel_mode and orient from the role');
        ysp_dpx('close', xh);
    else
        disp('skip: ysp_dpx is not built');
    end
    ysp_rigfile('close', ep);
    ysp_rigfile('close', p);

    % ---- the sound device and the display (3.2.0, ysp/rigfile.h v0.13.0, OUTPUTS) ----
    op = ysp_rigfile('new', 'booth-3');
    oi = ysp_rigfile('info', op);
    check(isempty(oi.audio) && isempty(oi.monitor), 'info: no audio, no monitor');
    h0 = ysp_rigfile('hash', op);
    ysp_rigfile('set_audio', op, 'ALC3246 Analog');
    ysp_rigfile('set_monitor', op, 'DELL U2412M', [1920 0 1920 1200]);
    oi = ysp_rigfile('info', op);
    check(strcmp(oi.audio.device, 'ALC3246 Analog'), 'info: audio.device');
    check(strcmp(oi.monitor.name, 'DELL U2412M') && isequal(oi.monitor.bounds, [1920 0 1920 1200]), 'info: monitor');
    check(~strcmp(ysp_rigfile('hash', op), h0), 'the hash changes with audio and monitor');
    txt = ysp_rigfile('text', op);
    check(~isempty(strfind(txt, '"device": "ALC3246 Analog"')) && ~isempty(strfind(txt, '"bounds": [1920, 0, 1920, 1200]')), ...
          'text: audio and monitor'); %#ok<STREMP>
    rp = ysp_rigfile('parse', txt);
    ri = ysp_rigfile('info', rp);
    check(isequal(ri.audio, oi.audio) && isequal(ri.monitor, oi.monitor), 'a round trip through the text');
    ysp_rigfile('close', rp);
    ysp_rigfile('set_monitor', op, '', [-2560 0 2560 1440]);   % bounds only
    oi = ysp_rigfile('info', op);
    check(isempty(oi.monitor.name) && isequal(oi.monitor.bounds, [-2560 0 2560 1440]), 'monitor: bounds only');
    ysp_rigfile('set_monitor', op, 'LG 27GN950', []);         % name only
    oi = ysp_rigfile('info', op);
    check(strcmp(oi.monitor.name, 'LG 27GN950') && isempty(oi.monitor.bounds), 'monitor: name only');
    % a refused value changes nothing, with the reader's message
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, '', [0 0 0 1080]));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, ['a' char(9) 'b'], []));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, repmat('n', 1, 64), []));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, '', []));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, 'x', [0 0 1920]));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, 'x', [0 0 1920.5 1080]));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, 'x', [0 0; 1920 1080]));   % 1x4 only
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, 'x', [0; 0; 1920; 1080]));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_monitor', op, ['DELL' char(0) 'x'], []));   % C would cut it
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_audio', op, ['ALC' char(0) 'x']));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_audio', op, ''));
    expect_error('ysp_rigfile:arg', @() ysp_rigfile('set_audio', op, repmat('d', 1, 256)));
    expect_error('ysp_rigfile:usage', @() ysp_rigfile('set_monitor', op, 'x'));
    oi = ysp_rigfile('info', op);
    check(strcmp(oi.monitor.name, 'LG 27GN950') && strcmp(oi.audio.device, 'ALC3246 Analog'), 'a refusal changes nothing');
    try
        ysp_rigfile('set_monitor', op, '', [0 0 0 1080]);
    catch e
        check(~isempty(strfind(e.message, 'monitor.bounds')), 'the reader''s message: %s', e.message); %#ok<STREMP>
    end
    ysp_rigfile('clear_audio', op);
    ysp_rigfile('clear_monitor', op);
    oi = ysp_rigfile('info', op);
    check(isempty(oi.audio) && isempty(oi.monitor) && strcmp(ysp_rigfile('hash', op), h0), 'clear_audio, clear_monitor');
    ysp_rigfile('close', op);

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_rigfile": {');
    check(~isempty(k0), 'signatures: a ysp_rigfile entry');
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 25 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    % each command with a profile, so a command the MEX lacks gets past
    % the argument count to 'unknown command'; 'save' would write the
    % user's profile
    for i = 1:numel(cmds)
        if strcmp(cmds{i}, 'save'), continue; end
        pp = ysp_rigfile('new');
        m = '';
        try
            ysp_rigfile(cmds{i}, pp);
        catch e
            m = e.message;
        end
        check(isempty(strfind(m, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        if ~strcmp(cmds{i}, 'close'), ysp_rigfile('close', pp); end
    end
    pp = ysp_rigfile('new');
    m = '';
    try, ysp_rigfile('nosuch', pp); catch e, m = e.message; end
    ysp_rigfile('close', pp);
    check(~isempty(strfind(m, 'unknown command')), 'signatures: the loop can see an unknown command (%s)', m); %#ok<STREMP>
    fam = regexp(ent, '"name": "family",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', ...
                 'tokens', 'once');
    pp = ysp_rigfile('new');
    try, ysp_rigfile('bind', pp, 'x', 1, 'k'); catch e, msg = e.message; end
    ysp_rigfile('close', pp);
    check(isequal(choices(fam{1}), choices(msg(strfind(msg, 'one of'):end))), 'signatures: family choices (%s)', msg);

    fprintf('PASS (%d checks)\n', YSP_RIGFILE_CHECKS);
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

function check(cond, msg, varargin)
    global YSP_RIGFILE_CHECKS %#ok<GVMIS>
    YSP_RIGFILE_CHECKS = YSP_RIGFILE_CHECKS + 1;
    if ~cond
        error('test_mex_rigfile:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    try
        f();
    catch e
        check(strcmp(e.identifier, id), 'expected %s, got %s: %s', id, e.identifier, e.message);
        return;
    end
    check(false, 'expected the error %s', id);
end
