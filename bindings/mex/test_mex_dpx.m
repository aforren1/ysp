function test_mex_dpx()
%TEST_MEX_DPX  Key checks of the ysp_dpx MEX function on the simulated VPixx
%   system (ysp_dpx('sim_reset'), tests/adapt/dpx_fake.h): no device, no
%   VPixx install. Runs in MATLAB and in Octave. Prints PASS with the number
%   of checks, or stops with the error of the first check that failed. Build
%   first (run build.m), then from this directory: test_mex_dpx.

    global YSP_DPX_CHECKS %#ok<GVMIS>
    YSP_DPX_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_dpx('version');
    fprintf('ysp_dpx %s (ysp/dpx.h %s)\n', bv, hv);
    T = 8333333;   % a measured 120 Hz period, ns (the C test's)

    % one way: the events' numbers only (ysp.input's sets); every other enum is a name
    c = ysp_dpx('constants');
    check(isequal(sort(fieldnames(c))', sort({'Kind', 'EventType', 'EventFlag', 'Tier', 'MAX_SUBFRAMES'})), ...
          'constants: the numeric sets only');
    check(c.Kind.BOX == 5 && c.Kind.SYNC == 7 && c.EventType.PRESS == 1 && c.EventFlag.DEVTICKS == 16 && ...
          c.Tier.UNKNOWN == 0 && c.MAX_SUBFRAMES >= 12, 'constants');
    expect_error('ysp_dpx:usage', @() ysp_dpx('strerror', -7));
    expect_error('ysp_dpx:usage', @() ysp_dpx('seq_name', 'quad4x'));
    check(ysp_dpx('seq_min_rev', 'quad4x') > 0 && ysp_dpx('seq_min_rev', 'QUAD4X') > 0, 'seq_min_rev, any case');
    expect_error('ysp_dpx:arg', @() ysp_dpx('seq_min_rev', 32));
    t0 = ysp_dpx('now');
    check(t0 > 0 && abs(ysp_dpx('now') - t0) < 1, 'now');

    % ---- sub-frames: the C test's QUAD4X and QUAD12X ----
    sf = ysp_dpx('subframes', 'quad4x', 1920, 1080, int64(T));
    check(strcmp(sf.prog, 'quad4x') && isequal(sf.flags, {'equal_slots'}) && ~isfield(sf, 'name'), 'subframes names');
    check(sf.n == 4 && numel(sf.subframes) == 4 && isa(sf.period_ns, 'int64') && sf.period_ns == T, 'QUAD4X');
    check(isequal([sf.subframes.x], [0 960 0 960]) && isequal([sf.subframes.y], [0 0 540 540]), 'QUAD4X layout');
    on = double([sf.subframes.onset_ns]);
    check(isequal(on, floor(((0:3) * T + 2) / 4)), 'QUAD4X onsets');
    check(sum(double([sf.subframes.dur_ns])) == T && sf.latency_ns == T, 'QUAD4X durations');
    expect_error('ysp_dpx:arg', @() ysp_dpx('subframes', 37, 1920, 1080, T / 1e9));
    sf = ysp_dpx('subframes', 'quad12x', 1920, 1080, T / 1e9);
    ch = {sf.subframes.channel};
    check(sf.n == 12 && isequal(ch, [repmat({'r'}, 1, 4), repmat({'g'}, 1, 4), repmat({'b'}, 1, 4)]) && ...
          strcmp(sf.subframes(1).view, 'both'), 'QUAD12X');
    check(isequal(double([sf.subframes.onset_ns]), floor(((0:11) * T + 6) / 12)), 'QUAD12X onsets');
    sf = ysp_dpx('subframes', 'quad4x', 1920, 1080, int64(T), true);
    check(any(strcmp(sf.flags, 'flip_x')) && ~any(strcmp(sf.flags, 'flip_y')), 'rear projection flips x');
    sf = ysp_dpx('subframes', 'quad4x', 1920, 1080, int64(T), false, true);
    check(any(strcmp(sf.flags, 'flip_y')), 'ceiling mount flips y');
    % an old orient bit mask is refused, not read as true
    expect_error('ysp_dpx:arg', @() ysp_dpx('subframes', 'quad4x', 1920, 1080, int64(T), 3));
    sf = ysp_dpx('subframes', 'rgb180', 1920, 1080, int64(16666667));
    check(isnan(sf.subframes(1).dur) && sf.subframes(1).dur_ns == -1, 'unknown time: NaN, int64(-1)');
    expect_error('ysp_dpx:arg', @() ysp_dpx('subframes', 'quad4x', 1921, 1080, int64(T)));
    expect_error('ysp_dpx:unsupported', @() ysp_dpx('subframes', 'custom', 1920, 1080, int64(T)));
    % k * period overflowed int64 before ysp/dpx.h 0.1.1
    expect_error('ysp_dpx:arg', @() ysp_dpx('subframes', 'quad12x', 1920, 1080, intmax('int64')));
    expect_error('ysp_dpx:arg', @() ysp_dpx('subframes', 'quad12x', 1920, 1080, int64(0)));
    % INT64_MAX / 13 exactly: Octave 7.3's idivide gives one more
    % (709490156681136601), so the value is built from its 32-bit halves
    sf = ysp_dpx('subframes', 'quad12x', 1920, 1080, typecast(uint32([3634203096 165191049]), 'int64'));
    check(sf.subframes(12).onset_ns + sf.subframes(12).dur_ns == sf.period_ns, 'QUAD12X largest period');

    % ---- encoders: planes of a MATLAB image ----
    v = uint16(reshape(mod((0:31) * 4099, 65536), 4, 8));
    rgb = ysp_dpx('m16_encode', v);
    check(isa(rgb, 'uint8') && isequal(size(rgb), [size(v), 3]), 'm16 size');
    check(isequal(rgb(:, :, 1), uint8(bitshift(v, -8))) && isequal(rgb(:, :, 2), uint8(bitand(v, 255))) && ...
          all(all(rgb(:, :, 3) == 0)), 'm16 planes');
    ov = uint8(reshape(1:numel(v), size(v)));
    [back, ob] = ysp_dpx('m16_decode', ysp_dpx('m16_encode', v, ov));
    check(isequal(back, v) && isequal(ob, ov), 'm16 round trip');
    u = ysp_dpx('m16_encode', [0 0.5 1]);
    check(isequal(size(u), [1 3 3]) && isequal(u(1, :, 1), uint8([0 128 255])), 'm16 from 0..1');
    col = uint16([1; 258; 65535]);   % a column keeps its orientation
    cr = ysp_dpx('m16_encode', col);
    check(isequal(size(cr), [3 1 3]) && isequal(cr(:, 1, 1), uint8([0; 1; 255])), 'm16 column');
    check(isequal(ysp_dpx('m16_decode', cr), col), 'm16 column round trip');
    img = uint16(reshape(mod((1:2 * 3 * 3) * 7919, 65536), 2, 3, 3));
    c48 = ysp_dpx('c48_encode', img);
    check(isequal(size(c48), [2 6 3]), 'c48 size');
    check(isequal(c48(:, 1:2:end, :), uint8(bitshift(img, -8))) && isequal(c48(:, 2:2:end, :), uint8(bitand(img, 255))), ...
          'c48 pixel pairs');
    check(isequal(ysp_dpx('c48_decode', c48), img), 'c48 round trip');
    check(ysp_dpx('u16_from_unit', 1) == 65535 && ysp_dpx('u16_from_unit', 0.5) == 32768, 'u16_from_unit');

    % ---- capabilities ----
    [a, why] = ysp_dpx('cap', struct('model', 'datapixx3', 'firmware', 27), 'pixel_b');
    check(strcmp(a, 'yes') && ~isempty(why), 'cap yes');
    check(strcmp(ysp_dpx('cap', struct('model', 'datapixx3', 'firmware', 26), 'pixel_b'), 'no'), 'cap no');
    check(strcmp(ysp_dpx('cap', struct('model', 'datapixx3', 'firmware', 27), 'pixel'), 'try'), 'cap try');
    check(strcmp(ysp_dpx('cap', struct('model', 'viewpixx', 'firmware', 60), 'pixel_b'), 'no'), 'cap B: a DATAPixx3 only (0.1.2)');
    check(strcmp(ysp_dpx('cap', struct('model', 'datapixx', 'firmware', 60), 'pixel'), 'no'), 'cap RGB: not on a DATAPixx (0.1.2)');
    check(strcmp(ysp_dpx('cap', struct('model', 'datapixx', 'firmware', 60), 'pixel_gb'), 'no'), 'cap GB: not on a DATAPixx (0.1.2)');
    caps = ysp_dpx('caps', struct('model', 'datapixx3', 'has', {{'propixx'}}, 'ppx_firmware', 6));
    check(strcmp(caps.seq.answer, 'yes') && isfield(caps, 'dout_sched'), 'caps');
    % names only: a number is refused for every enum argument
    expect_error('ysp_dpx:arg', @() ysp_dpx('cap', struct('model', 3), 'seq'));
    expect_error('ysp_dpx:arg', @() ysp_dpx('cap', struct('model', 'datapixx3'), 32));
    expect_error('ysp_dpx:arg', @() ysp_dpx('cap', struct('model', 'datapixx3'), 'quad4x'));
    expect_error('ysp_dpx:arg', @() ysp_dpx('caps', struct('model', 'datapixx3', 'has', 1)));

    % ---- open on the simulated system ----
    ysp_dpx('sim_reset');
    h = ysp_dpx('open', struct('role', 'rig', 'lib', '@sim', 'retry', 0.05, 'box_bits', 31, 'sync_bits', 256, ...
                               'active_low', 31));
    check(strcmp(ysp_dpx('state', h), 'running'), 'running');
    id = ysp_dpx('identity', h);
    check(strcmp(id.model, 'datapixx3') && strcmp(id.serial, 'DP3-123456') && ...
          isequal(id.has, {'propixx', 'trackpixx'}) && ~isfield(id, 'model_name'), 'identity');
    info = ysp_dpx('info', h);
    check(strcmp(info.role, 'rig') && info.simulated && strcmp(info.lib, '@sim'), 'info');
    check(strcmp(ysp_dpx('cap', h, 'din_log'), 'yes'), 'cap of the handle');
    src = ysp_dpx('source', h);
    check(strcmp(src.kind, 'box') && strcmp(src.tier, 'unknown') && islogical(src.partial), 'source');
    expect_error('ysp_dpx:state', @() ysp_dpx('open', struct('role', 'second', 'lib', '@sim')));
    expect_error('ysp_dpx:state', @() ysp_dpx('sim_reset'));
    li = ysp_dpx('lib_info');
    check(li.sim_open, 'lib_info');

    % events: button 1 down then up, bit 8 low, on known past times
    pause(0.02);
    tp = ysp_dpx('now') - 0.010;
    ysp_dpx('sim_din', hex2dec('FFFE'), tp);
    ysp_dpx('sim_din', hex2dec('FEFF'), tp + 0.004);
    ev = collect(h, 3);
    box = ev([ev.kind] == c.Kind.BOX);
    sync = ev([ev.kind] == c.Kind.SYNC);
    check(numel(box) == 2 && box(1).type == c.EventType.PRESS && box(2).type == c.EventType.RELEASE && ...
          box(1).control == 1, 'box events');
    check(~isempty(sync) && sync(end).control == 9, 'sync event');
    % the fake's clock maps within the fit's bracket; 1 ms allows a loaded CI runner
    check(all(abs([box.t] - [tp, tp + 0.004]) < 1e-3), 'event times: worst %g s', max(abs([box.t] - [tp, tp + 0.004])));
    check(isa(box(1).t_ns, 'int64') && bitand(box(1).flags, c.EventFlag.DEVTICKS) > 0, 't_ns, devticks');
    names = fieldnames(ev);
    check(isequal(names', {'t', 't_ns', 'device', 'control', 'code', 'mods', 'kind', 'type', 'flags', 'stamp', ...
                           'unc', 'x', 'y', 'value', 'aux', 'ticks'}), 'event field order');
    tic; e1 = ysp_dpx('wait', h, 0.2); w = toc;
    check(isempty(e1) && w >= 0.15 && w < 2, 'wait times out');

    % outputs
    ysp_dpx('records', h);
    ysp_dpx('set', h, hex2dec('A50000'), hex2dec('FF0000'));
    r = ysp_dpx('sim_registers');
    check(r.dout == hex2dec('A50000'), 'set');
    waitfor_marks(h, 1);
    ysp_dpx('pulse', h, 12, 0.002);
    d = ysp_dpx('sim_dout');
    check(d(end - 1).value == hex2dec('A5000C') && d(end).value == hex2dec('A50000') && d(end).scheduled, 'pulse edges');
    check(double(d(end).device_ns - d(end - 1).device_ns) == 2e6, 'pulse width on the device');
    waitfor_marks(h, 2);
    ysp_dpx('vsync', h, hex2dec('123456'), 0, ysp_dpx('now') + 0.01);
    waitfor_marks(h, 3);
    d = ysp_dpx('sim_dout');
    check(d(end).value == hex2dec('123456') && ~d(end).scheduled, 'vsync');
    recs = ysp_dpx('records', h);
    kinds = cellfun(@(x) x.kind, recs, 'UniformOutput', false);
    outs = recs(strcmp(kinds, 'out'));
    marks = recs(strcmp(kinds, 'mark'));
    check(numel(outs) == 3 && outs{2}.code == 12 && isequal(outs{2}.flags, {'device_timed', 'pulse'}), 'out records');
    check(numel(marks) >= 3 && isa(marks{1}.device_ns, 'uint64'), 'mark records');
    s = ysp_dpx('stats', h);
    check(s.outs == 3 && s.marks >= 3 && s.polls > 0 && s.fit.ready && strcmp(s.state, 'running') && ...
          ~isfield(s, 'state_name'), 'stats');
    check(s.flips == 0 && s.flips_failed == 0 && strcmp(s.out_err, 'ok') && s.out_err_out == 0, 'stats flips');
    expect_error('ysp_dpx:arg', @() ysp_dpx('pulse', h, 70000, 0.001));
    expect_error('ysp_dpx:arg', @() ysp_dpx('pulse', h, 1, 50e-9));

    % configuration
    ysp_dpx('seq_set', h, 'quad4x');
    check(strcmp(ysp_dpx('seq_get', h), 'quad4x'), 'seq_set, seq_get');
    vi = ysp_dpx('video', h);
    check(strcmp(vi.seq, 'quad4x') && strcmp(vi.mode, 'c24') && isa(vi.period_ns, 'int64') && vi.w == 1920 && ...
          ~isfield(vi, 'orient') && ~isfield(vi, 'mode_name'), 'video');
    ysp_dpx('vid_mode', h, 'M16');   % any case
    r = ysp_dpx('sim_registers');
    check(strcmp(r.vid, 'm16'), 'vid_mode');
    expect_error('ysp_dpx:arg', @() ysp_dpx('vid_mode', h, 2));
    expect_error('ysp_dpx:arg', @() ysp_dpx('vid_mode', h, 'rgb'));
    expect_error('ysp_dpx:arg', @() ysp_dpx('pixel_mode', h, 1));
    expect_error('ysp_dpx:arg', @() ysp_dpx('pixel_mode', h, 'm16'));
    expect_error('ysp_dpx:arg', @() ysp_dpx('seq_set', h, 32));
    expect_error('ysp_dpx:arg', @() ysp_dpx('psync', h, 2^32 + 5));
    ysp_dpx('pixel_mode', h, 'b');
    r = ysp_dpx('sim_registers');
    check(r.pixel ~= 0, 'pixel_mode');
    ysp_dpx('pixel_mode', h, 'off');
    clut = reshape(mod((0:767) * 257, 65536), 3, 256)';
    ysp_dpx('vid_clut', h, clut);
    check(isequal(ysp_dpx('sim_clut'), clut), 'vid_clut');
    ysp_dpx('sim_accept', [], {'c24', 'l48', 'm16', 'l48d', 'm16d', 'c36d', 'rb24', 'rb3d', 'm16g'});
    expect_error('ysp_dpx:arg', @() ysp_dpx('sim_accept', [], 65535));
    ysp_dpx('records', h);
    expect_error('ysp_dpx:readback', @() ysp_dpx('vid_mode', h, 'c48'));
    check(~isempty(ysp_dpx('error', h)), 'error after a refusal');
    recs = ysp_dpx('records', h);
    cfg = recs(cellfun(@(x) strcmp(x.kind, 'config'), recs));
    check(~isempty(cfg) && strcmp(cfg{end}.what, 'vid_mode') && strcmp(cfg{end}.asked, 'c48') && ...
          strcmp(cfg{end}.got, 'm16') && strcmp(cfg{end}.result, 'readback'), 'config record names');
    ysp_dpx('psync', h, 1079, true);
    r = ysp_dpx('sim_registers');
    check(r.psync_line == 1079, 'psync');

    % LOST and reconnect
    ysp_dpx('sim_unplug');
    check(wait_until(@() strcmp(ysp_dpx('state', h), 'lost')), 'lost');
    expect_error('ysp_dpx:state', @() ysp_dpx('pulse', h, 1, 0.001));
    ysp_dpx('sim_replug');
    check(wait_until(@() strcmp(ysp_dpx('state', h), 'running')), 'reconnected');
    s = ysp_dpx('stats', h);
    check(s.opens == 2, 'opens');
    % refused while lost, yet counted (ysp/dpx.h v0.2.0)
    check(s.outs_failed == 1 && strcmp(s.out_err, 'state') && s.out_err_out > 0, 'refused output counted');
    recs = ysp_dpx('records', h);
    st = recs(cellfun(@(x) strcmp(x.kind, 'state'), recs));
    check(any(cellfun(@(x) strcmp(x.new, 'lost') && strcmp(x.why, 'disconnected'), st)) && ...
          ~isfield(st{1}, 'new_name'), 'state records');

    ysp_dpx('close', h);
    expect_error('ysp_dpx:handle', @() ysp_dpx('state', h));
    r = ysp_dpx('sim_registers');
    check(r.open == 0, 'closed');

    % an old PROPixx refuses QUAD12X
    ysp_dpx('sim_reset', struct('firmware', struct('propixx', 10)));
    h = ysp_dpx('open', struct('role', 'rig', 'lib', '@sim'));
    expect_error('ysp_dpx:unsupported', @() ysp_dpx('seq_set', h, 'quad12x'));
    ysp_dpx('close', h);
    expect_error('ysp_dpx:arg', @() ysp_dpx('sim_reset', struct('firmware', struct('PROPIXX9', 10))));
    expect_error('ysp_dpx:arg', @() ysp_dpx('sim_reset', struct('models', 3)));
    expect_error('ysp_dpx:arg', @() ysp_dpx('sim_reset', struct('accept_pixel', 7)));
    expect_error('ysp_dpx:arg', @() ysp_dpx('sim_reset', struct('accept_pixel', {{'off'}})));
    % a DATAPixx3 alone: no PROPixx, video's seq is ''
    ysp_dpx('sim_reset', struct('models', {{'datapixx3'}}));
    h = ysp_dpx('open', struct('role', 'rig', 'lib', '@sim'));
    vi = ysp_dpx('video', h);
    check(isempty(vi.seq) && strcmp(ysp_dpx('cap', h, 'seq'), 'no'), 'no PROPixx: seq ''''');
    ysp_dpx('close', h);

    % clear closes an open handle (mexAtExit)
    ysp_dpx('sim_reset');
    h = ysp_dpx('open', struct('role', 'rig', 'lib', '@sim')); %#ok<NASGU>
    clear ysp_dpx
    ysp_dpx('sim_reset');   % refused if the handle were still open
    check(true, 'clear closed the handle');

    % the real libdpx: no device here, or no libdpx: a clean error either way
    try
        h = ysp_dpx('open', struct('role', 'real'));
        ysp_dpx('close', h);
        fprintf('a VPixx device answered: the real-libdpx check is skipped\n');
    catch e
        check(any(strcmp(e.identifier, {'ysp_dpx:dpx', 'ysp_dpx:nolib'})), 'real libdpx: %s', e.identifier);
    end

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    % last: its 'devices' call loads the real libdpx, which a later 'clear' would leave loaded
    check_signatures(here);

    fprintf('PASS: %d checks\n', YSP_DPX_CHECKS);
end

function check_signatures(here)
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    at = strfind(txt, '"ysp_dpx"');
    if isempty(at)
        fprintf('functionSignatures.json has no ysp_dpx entry yet: the signature check is skipped\n');
        return;
    end
    % this entry only: up to the next top-level ysp_ key, or the end
    sec = txt(at(1):end);
    nxt = regexp(sec(2:end), '\n\s{0,4}"ysp_[a-z]+"\s*:', 'once');
    if ~isempty(nxt), sec = sec(1:nxt); end
    tok = regexp(sec, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 51 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_dpx(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    % the choices are the table's names: the MEX's own refusal lists them
    ysp_dpx('sim_reset');
    h = ysp_dpx('open', struct('role', 'sig', 'lib', '@sim'));
    pairs = {'pixel_mode', 'mode'; 'vid_mode', 'mode'; 'seq_set', 'prog'};
    for i = 1:size(pairs, 1)
        pat = ['choices=\{''' pairs{i, 1} '''\}"\s*\]\s*\},\s*\{[^}]*\},\s*\{\s*"name": "' pairs{i, 2} ...
               '",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'];
        want = regexp(sec, pat, 'tokens', 'once');
        msg = '';
        try, ysp_dpx(pairs{i, 1}, h, 'x'); catch e, msg = e.message; end
        check(~isempty(want) && isequal(choices(want{1}), choices(msg(strfind(msg, 'one of'):end))), ...
              'signatures: %s choices (%s)', pairs{i, 1}, msg);
    end
    ysp_dpx('close', h);
    want = regexp(sec, '"name": "feature",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', ...
                  'tokens', 'once');
    msg = '';
    try, ysp_dpx('cap', struct('model', 'datapixx3'), 'x'); catch e, msg = e.message; end
    check(~isempty(want) && isequal(choices(want{1}), choices(msg(strfind(msg, 'one of'):end))), ...
          'signatures: cap choices (%s)', msg);
end

function c = choices(list)
    % "'a','b'" or "'a', 'b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ev = collect(h, n)
    ev = ysp_dpx('poll', h);
    t = tic;
    while numel(ev) < n && toc(t) < 5
        ev = [ev, ysp_dpx('wait', h, 0.2)]; %#ok<AGROW>
    end
end

function waitfor_marks(h, n)
    % one marker register: the poll reads it before the next output takes it over
    t = tic;
    s = ysp_dpx('stats', h);
    while s.marks < n && toc(t) < 2
        pause(0.001);
        s = ysp_dpx('stats', h);
    end
end

function ok = wait_until(f)
    t = tic;
    ok = f();
    while ~ok && toc(t) < 2
        pause(0.001);
        ok = f();
    end
end

function check(cond, msg, varargin)
    global YSP_DPX_CHECKS %#ok<GVMIS>
    YSP_DPX_CHECKS = YSP_DPX_CHECKS + 1;
    if ~cond
        error('test_mex_dpx:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_DPX_CHECKS %#ok<GVMIS>
    YSP_DPX_CHECKS = YSP_DPX_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_dpx:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_dpx:fail', 'FAIL: expected %s, nothing was raised', id);
end
