function test_mex_timeline()
%TEST_MEX_TIMELINE  Key checks of the ysp_timeline MEX function. Runs in MATLAB
%   and in Octave. Prints PASS, or stops with the error of the first check
%   that failed. Build first (run build.m), then from this directory:
%   test_mex_timeline. tests/adapt/timeline_test.c checks the header itself;
%   this checks that the binding drives it as the C API does, that every
%   enum is a name (one per value; a number is refused), and that
%   functionSignatures.json matches the MEX.

    global YSP_TL_CHECKS %#ok<GVMIS>
    YSP_TL_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_timeline('version');
    fprintf('ysp_timeline %s (ysp/timeline.h %s)\n', bv, hv);
    K = ysp_timeline('constants');
    check(isequal(fieldnames(K), {'Ease'; 'Kind'; 'EventFlag'}) && K.Kind.TRIGGER == 1 && K.Kind.TARGET_SET == 7 && ...
          K.EventFlag.SKIPPED == 4 && K.Ease.CUBIC_OUT == 9 && K.Ease.BEZIER == 6, ...
          'constants: the sets of the numeric arrays only');

    P = 16666667;            % a 60 Hz period, ns
    T0 = 10e9;               % the first onset, ns
    on = @(i) (T0 + i * P) / 1e9;
    per = P / 1e9;
    FIX = 1; GRATING = 2; CONTRAST = 3; TRIAL = 1;

    % ---- the manual's trial by calls: values and landing records
    h = ysp_timeline('open', struct('channels', 3));
    build_trial(h);
    ysp_timeline('anchor', h, TRIAL, on(0));
    V = zeros(80, 3); EV = cell(80, 1);
    for i = 0:79
        [v, ev] = ysp_timeline('evaluate', h, on(i), per, i);
        V(i + 1, :) = v; EV{i + 1} = ev;
    end
    check(isequal(V(1, 1:2), [1 0]) && isequal(V(30, 1:2), [1 0]) && isequal(V(31, 1:2), [0 1]), 'fix and grating swap on frame 30');
    e = EV{31};
    check(numel(e) == 3 && isequal([e.kind], [3 2 1]) && isequal([e.target], [FIX GRATING 0]) && e(3).code == 12, 'frame 30: offset, onset, trigger');
    check(all([e.frame] == 30) && all([e.residual_ns] == int64(10)) && e(1).onset_ns == int64(T0 + 30 * P), 'landing records, exact ns');
    check(e(3).kind == K.Kind.TRIGGER && ~isfield(e, 'kind_name') && e(1).time == 0.5, 'kind a number, one field; seconds');
    for i = 30:36
        u = min(max((i * P - 5e8) / 1e8, 0), 1);
        check(abs(V(i + 1, 3) - 0.5 * (1 - cos(pi * u)) / 2) < 1e-6, 'cosine ramp at frame %d', i);
    end
    check(V(72, 2) == 1 && V(73, 2) == 0 && V(73, 3) == 0, 'grating off at 1.2 s, frame 72');
    rec = ysp_timeline('events', h, TRIAL);
    check(numel(rec) == 5 && all(bitand([rec.flags], K.EventFlag.FIRED)), 'the record: every event fired');

    % ---- rewind replays bit for bit
    f1 = ysp_timeline('field', h, [0 0]);
    q = ysp_timeline('seq', h, TRIAL);
    ysp_timeline('tween_to', q, f1, [300 120], 0.4, 'cubic_out');
    ysp_timeline('at', q, 0.45);
    ysp_timeline('animate', q, f1, 'to', [0 0], 'duration', 0.3, 'ease', 'quad_in_out', 'yoyo', true, 'cycles', 2);
    ysp_timeline('at', q, 0.8);
    ysp_timeline('tween_set', q, f1, [5 6]);
    ysp_timeline('anchor', h, TRIAL, on(100));
    A = play(h, @(i) on(100 + i), per, 100);
    ysp_timeline('anchor', h, TRIAL, on(300));
    B = play(h, @(i) on(300 + i), per, 300);
    check(isequal(A.v, B.v) && isequal(A.f, B.f) && isequal(A.k, B.k) && isequal(A.r, B.r), 'a rewind replays values, fields and records');
    sets = ysp_timeline('events', h, TRIAL);
    sets = sets([sets.kind] == K.Kind.TARGET_SET);
    check(numel(sets) == 1 && sets.user == uint64(f1) && sets.value == 5, 'a set''s record names its field');
    ysp_timeline('close', h);

    % ---- the op table gives the calls' trial; a seek gives continuous play
    a = ysp_timeline('open', struct('channels', 3));
    b = ysp_timeline('open', struct('channels', 3));
    build_trial(a);
    ops = {{'on', FIX}, {'wait', 0.5}, {'off', FIX}, {'on', GRATING}, {'trigger', 12}, ...
           {'to', CONTRAST, 0.5, 'duration', 0.1, 'ease', 'cosine'}, {'wait', 0.6}, ...
           {'then', CONTRAST, 0, 'duration', 0.1, 'ease', 'cosine'}, {'off', GRATING}};
    ysp_timeline('check_ops', b, TRIAL, ops);
    ysp_timeline('run', ysp_timeline('seq', b, TRIAL), ops);
    ysp_timeline('anchor', a, TRIAL, on(0));
    ysp_timeline('anchor', b, TRIAL, on(0));
    A = play(a, on, per, 0); B = play(b, on, per, 0);
    check(isequal(A.v, B.v) && isequal(A.k, B.k) && isequal(A.r, B.r), 'op table = calls');
    for k = [1 30 31 50]
        c = ysp_timeline('open', struct('channels', 3));
        build_trial(c);
        ysp_timeline('skip', c, TRIAL, on(k), k * P / 1e9);
        C = play(c, @(i) on(k + i), per, 0, 90 - k);
        check(isequal(C.v, A.v(k + 1:90, :)), 'a seek to frame %d gives continuous play', k);
        ysp_timeline('close', c);
    end
    bad = ops; bad{6} = {'to', CONTRAST, 0.5, 'duration', 0.1, 'cycles', Inf};   % forever: not in a table
    expect_error('ysp_timeline:arg', @() ysp_timeline('check_ops', a, TRIAL, bad));
    try
        ysp_timeline('check_ops', a, TRIAL, bad);
    catch err
        check(~isempty(strfind(err.message, 'op 6')), 'check_ops names the op (1-based)');
    end
    ysp_timeline('close', a); ysp_timeline('close', b);

    % ---- fields: from, fromTo, int, stagger, callbacks as events, kill
    h = ysp_timeline('open', struct('channels', 0, 'fields', 8, 'tweens', 32));
    x = ysp_timeline('field', h, 2);
    k = ysp_timeline('field', h, 0, 'int');
    dots = ysp_timeline('fields', h, 3, 0);
    q = ysp_timeline('seq', h, TRIAL);
    ysp_timeline('tween_to', q, x, 12, 1.0);
    ysp_timeline('tween_to', q, k, 10, 1.0);
    ysp_timeline('animate', q, dots, 'to', 1, 'duration', 0.1, 'stagger', 0.1, 'on_complete', true);
    c = ysp_timeline('cursor', q);
    check(abs(c.prev_end - 0.3) < 1e-12, 'a stagger is one child from its first start to its last end');
    ysp_timeline('anchor', h, TRIAL, on(0));
    [~, ~, F] = ysp_timeline('evaluate', h, on(0), per);
    check(F(1, x) == 2, 'the rest value before the first write');
    [~, ev, F] = ysp_timeline('evaluate', h, on(30), per);
    check(abs(F(1, x) - (2 + 10 * 30 * P / 1e9)) < 1e-4 && F(1, k) == round(10 * 30 * P / 1e9), 'float and int fields');
    check(numel(ev) == 3 && all([ev.kind] == K.Kind.CALL_COMPLETE), 'on_complete events land in the report');
    check(isequal(ysp_timeline('field_value', h, dots(2)), 1), 'field_value');
    check(ysp_timeline('kill', h, x) == 1, 'kill');
    expect_error('ysp_timeline:arg', @() ysp_timeline('animate', q, dots([1 3]), 'to', 1, 'stagger', 0.1));
    expect_error('ysp_timeline:arg', @() ysp_timeline('tween_to', q, x, [1 2], 0.1));
    ysp_timeline('close', h);

    % ---- tracks, peek, rate, refusals
    h = ysp_timeline('open', struct('channels', 3, 'events', 4));
    ysp_timeline('set_keys', h, 1, TRIAL, [0 0 6 1; 1 10 0 0], [0 0 1 1]);
    ysp_timeline('set_track', h, 2, TRIAL, struct('samples', single(0:120), 'rate', 120));
    ysp_timeline('set_track', h, 3, TRIAL, struct('keys', [0 1 1; 2 * P / 1e9 0 1], 'period', 4 * P / 1e9));
    ysp_timeline('anchor', h, TRIAL, on(0));
    fl = zeros(1, 8);
    for i = 0:60
        v = ysp_timeline('evaluate', h, on(i), per, i);
        if i < 8, fl(i + 1) = v(3); end
    end
    check(abs(v(1) - 10 * 60 * P / 1e9) < 1e-4 && abs(v(2) - 120 * 60 * P / 1e9) < 1e-3, 'keyed (Bezier) and sampled tracks');
    check(isequal(fl, [1 1 0 0 1 1 0 0]), 'a repeating STEP flicker');
    id = ysp_timeline('add', h, struct('time', 1.5, 'kind', 'trigger', 'base', TRIAL, 'code', 4));
    pk = ysp_timeline('peek', h, TRIAL, on(61), on(61) + 1);
    check(numel(pk) == 1 && pk.id == id && pk.onset_ns == int64(T0 + 15e8), 'peek');
    ysp_timeline('rate', h, TRIAL, on(61), 1, 2);
    check(isequal(ysp_timeline('get_rate', h, TRIAL), [1 2]), 'rate');
    check(isempty(ysp_timeline('rt_time', h, 5, 1)), 'a stopped base has no RT time');
    expect_error('ysp_timeline:order', @() ysp_timeline('evaluate', h, on(0), per));
    expect_error('ysp_timeline:arg', @() ysp_timeline('anchor', h, TRIAL, -1));
    expect_error('ysp_timeline:arg', @() ysp_timeline('anchor', h, TRIAL, NaN));
    expect_error('ysp_timeline:bound', @() ysp_timeline('add', h, struct('time', 1, 'kind', 'onset', 'base', TRIAL, 'target', 1)));
    q = ysp_timeline('seq', h, TRIAL);
    expect_error('ysp_timeline:arg', @() ysp_timeline('on', q, 99));
    expect_error('ysp_timeline:arg', @() ysp_timeline('on', q, 1));          % sticky
    ysp_timeline('add', h, struct('time', {2, 3, 4}));
    expect_error('ysp_timeline:full', @() ysp_timeline('add', h, struct('time', 5)));
    ysp_timeline('close', h);
    expect_error('ysp_timeline:handle', @() ysp_timeline('values', h));
    expect_error('ysp_timeline:handle', @() ysp_timeline('on', q, 1));   % its sequences went with it

    % ---- one way: every enum a name, one name per value; numbers refused
    h = ysp_timeline('open', struct('channels', 4, 'fields', 2));
    f = ysp_timeline('field', h, 0);
    q = ysp_timeline('seq', h, TRIAL);
    for bad = {2, 'power2.out', 'sine.inout', 'none', 'quad.in', 'bezier', 'cosine ', [0 0 1]}
        expect_error('ysp_timeline:arg', @() ysp_timeline('to', q, 1, 1, 'duration', 0.1, 'ease', bad{1}));
        expect_error('ysp_timeline:arg', @() ysp_timeline('tween_to', q, f, 1, 0.1, bad{1}));
    end
    ysp_timeline('to', q, 1, 1, 'duration', 0.1, 'ease', 'CUBIC_OUT');        % a name, any case
    ysp_timeline('to', q, 2, 1, 'duration', 0.1, 'ease', [0.42 0 0.58 1]);    % a Bezier curve
    expect_error('ysp_timeline:arg', @() ysp_timeline('to', q, 3, 1, 'duration', 0.1, 'curve', [0 0 1 1]));
    for bad = {'forever', -1, 1.5}
        expect_error('ysp_timeline:arg', @() ysp_timeline('to', q, 3, 1, 'duration', 0.1, 'cycles', bad{1}));
        expect_error('ysp_timeline:arg', @() ysp_timeline('animate', q, f, 'to', 1, 'cycles', bad{1}));
    end
    expect_error('ysp_timeline:arg', @() ysp_timeline('animate', q, f, 'to', 1, 'overwrite', 'all'));
    cur = ysp_timeline('cursor', q);
    check(strcmp(cur.err, 'ok'), 'cursor: err is a name (%s)', cur.err);
    ysp_timeline('animate', ysp_timeline('seq', h, TRIAL), f, 'to', 1, 'duration', 0.1, 'cycles', Inf);   % forever
    try, ysp_timeline('on', q, 99); catch, end
    cur = ysp_timeline('cursor', q);
    check(strcmp(cur.err, 'arg'), 'cursor: the sticky error by name (%s)', cur.err);
    expect_error('ysp_timeline:arg', @() ysp_timeline('open', struct('lead', 'none')));
    ysp_timeline('close', ysp_timeline('open', struct('lead', -1)));          % -1: never early
    for bad = {'set', 3, 'none', 'SET_VALUE '}
        expect_error('ysp_timeline:arg', @() ysp_timeline('check_ops', h, TRIAL, {{bad{1}, 4, 1}}));
    end
    ysp_timeline('check_ops', h, TRIAL, {{'set_value', 4, 1}});
    % a user kind is 'user' or 'user+1' to 'user+239' (16 to 255), names only
    for bad = {5, 15, 16, 200, 256, 16.5, 'user+0', 'user+240', 'user+04', 'user4', 'user+', 'set_value', 0}
        expect_error('ysp_timeline:arg', @() ysp_timeline('add', h, struct('time', 1, 'kind', bad{1})));
    end
    try, ysp_timeline('add', h, struct('time', 1, 'kind', 'nokind')); catch e, msg = e.message; end
    check(~isempty(strfind(msg, '''user'', ''user+1'' to ''user+239''')), 'the refusal names the user range (%s)', msg); %#ok<STREMP>
    ysp_timeline('add', h, struct('time', {1, 2, 3, 4}, 'kind', {'user', 'MARK', 'user+184', 'USER+239'}, 'base', TRIAL));
    rec = ysp_timeline('events', h, TRIAL);
    check(numel(rec) == 4 && isequal(sort([rec.kind]), [K.Kind.MARK 16 200 255]) && K.Kind.USER == 16, ...
          'a user kind in by name, out as a number (a record is numeric)');
    for bad = {0, 'catmull'}
        expect_error('ysp_timeline:arg', @() ysp_timeline('set_track', h, 4, TRIAL, struct('samples', [0 1], 'rate', 10, 'interp', bad{1})));
    end
    ysp_timeline('set_track', h, 4, TRIAL, struct('samples', [0 1], 'rate', 10, 'interp', 'cubic'));
    ysp_timeline('close', h);

    % ---- periodic segments: a frame-locked square, a sine, sub-frame slots
    inf1 = ysp_timeline('periodic_info', 'slots', 4, 'slot', per);
    check(abs(inf1.hz - 1e9 / (4 * P)) < 1e-9 && abs(inf1.period - 4 * per) < 1e-9 && abs(inf1.high - 2 * per) < 1e-9 && inf1.duty == 0.5, ...
          'periodic_info: 4 slots at 60 Hz');
    expect_error('ysp_timeline:arg', @() ysp_timeline('periodic_info', 'slots', 1, 'slot', per));
    expect_error('ysp_timeline:arg', @() ysp_timeline('periodic_info', 'period', 0.1, 'slots', 4, 'slot', per));
    expect_error('ysp_timeline:arg', @() ysp_timeline('periodic_info', 'wave', 'saw', 'period', 0.1));
    expect_error('ysp_timeline:arg', @() ysp_timeline('periodic_info', 'freq', 7.5));
    a = ysp_timeline('open', struct('channels', 2));
    q = ysp_timeline('seq', a, TRIAL);
    e1 = ysp_timeline('periodic', q, 1, 'slots', 4, 'slot', per);            % open: the cursor stays
    e2 = ysp_timeline('periodic', q, 2, 'wave', 'sine', 'period', 0.1, 'lo', -1, 'hi', 1, 'cycles', 3);
    c = ysp_timeline('cursor', q);
    check(e1 == 0 && abs(e2 - 0.3) < 1e-12 && c.t == 0, 'periodic: the end, the cursor stays');
    ysp_timeline('wait', q, 1);
    ysp_timeline('to', q, 1, 0.25, 'ease', 'step');                         % closes the open square
    ops = {{'periodic', 1, 'slots', 4, 'slot', per}, ...
           {'periodic', 2, 'wave', 'sine', 'period', 0.1, 'lo', -1, 'hi', 1, 'cycles', 3}, ...
           {'wait', 1}, {'to', 1, 0.25, 'ease', 'step'}};
    b = ysp_timeline('open', struct('channels', 2));
    ysp_timeline('check_ops', b, TRIAL, ops);
    ysp_timeline('run', ysp_timeline('seq', b, TRIAL), ops);
    ysp_timeline('anchor', a, TRIAL, on(0));
    ysp_timeline('anchor', b, TRIAL, on(0));
    A = play(a, on, per, 0, 80); B = play(b, on, per, 0, 80);
    check(isequal(A.v, B.v), 'periodic: op table = calls');
    i = (0:59)';
    check(isequal(A.v(1:60, 1), double(mod(i, 4) < 2)), 'periodic: a 4-slot square, 2 hi and 2 lo');
    check(all(A.v(61:80, 1) == 0.25), 'periodic: the STEP to closes it at 1 s');
    t = (i(1:18) * P) / 1e9;
    check(max(abs(A.v(1:18, 2) - cos(2 * pi * t / 0.1))) < 1e-5 && all(A.v(19:22, 2) == A.v(19, 2)), 'periodic: a 3-cycle sine, then its end value');
    expect_error('ysp_timeline:arg', @() ysp_timeline('check_ops', b, TRIAL, {{'periodic', 1, 'slots', 1, 'slot', per}}));
    expect_error('ysp_timeline:usage', @() ysp_timeline('check_ops', b, TRIAL, {{'periodic', 1, 'slots'}}));
    ysp_timeline('close', b);
    % sub-frame slots on the grid: 4 slots a frame (QUAD4X), a square of 8 slots
    ysp_timeline('close', a);
    a = ysp_timeline('open', struct('channels', 2));
    s = per / 4;
    q = ysp_timeline('seq', a, TRIAL);
    ysp_timeline('at', q, 2);
    ysp_timeline('periodic', q, 1, 'slots', 8, 'slot', s);
    ysp_timeline('anchor', a, TRIAL, on(0) - 2);
    got = zeros(1, 40); want = got;
    for f = 0:9
        ysp_timeline('evaluate', a, on(f), per, f);
        for k = 0:3
            j = 4 * f + k;
            got(j + 1) = ysp_timeline('value_at', a, 1, on(f) + k * s, s);
            want(j + 1) = mod(j, 8) < 4;
        end
    end
    check(isequal(got, want), 'value_at: 4 hi and 4 lo slots of 8 at QUAD4X');
    expect_error('ysp_timeline:arg', @() ysp_timeline('value_at', a, 3, on(0), s));
    expect_error('ysp_timeline:arg', @() ysp_timeline('value_at', a, 1, on(0), -s));
    ysp_timeline('close', a);

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_timeline": {');
    check(~isempty(k0), 'signatures: a ysp_timeline entry');
    ent = entry(txt, k0(1));
    % each group: its commands, then the handle it takes (h: a timeline, q:
    % a sequence); every command is one the MEX knows
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"\s*\]\s*\}([^}\]]*)', 'tokens');
    cmds = {};
    for i = 1:numel(tok)
        names = choices(tok{i}{1});
        arg = regexp(tok{i}{2}, '"name": "(\w+)"', 'tokens', 'once');
        for j = 1:numel(names)
            cmds{end + 1} = names{j}; %#ok<AGROW>
            h = ysp_timeline('open', struct('channels', 1));
            q = ysp_timeline('seq', h, TRIAL);
            msg = '';
            try
                if ~isempty(arg) && strcmp(arg{1}, 'q'), ysp_timeline(names{j}, q); else, ysp_timeline(names{j}, h); end
            catch err
                msg = err.message;
            end
            check(isempty(regexp(msg, 'unknown (sequence )?command', 'once')), 'signatures: %s is a command (%s)', names{j}, msg);
            try, ysp_timeline('close', h); catch, end
        end
    end
    check(numel(cmds) == 65 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    % the ease choices are the table's names but 'bezier' (a curve is [x1 y1 x2 y2])
    ez = regexp(ent, '"name": "ease",\s*"kind": "namevalue",\s*"type": \[\s*\[\s*"char",\s*"choices=\{([^}]*)\}"', ...
                'tokens', 'once');
    h = ysp_timeline('open', struct('channels', 1));
    q = ysp_timeline('seq', h, TRIAL);
    try, ysp_timeline('to', q, 1, 1, 'ease', 1); catch err, msg = err.message; end
    ysp_timeline('close', h);
    want = setdiff(choices(msg(strfind(msg, 'one of'):end)), {'bezier'});
    check(isequal(sort(choices(ez{1})), sort(want)), 'signatures: ease choices (%s)', msg);

    fprintf('PASS (%d checks)\n', YSP_TL_CHECKS);
end

function build_trial(h)
    q = ysp_timeline('seq', h, 1);
    ysp_timeline('on', q, 1);
    ysp_timeline('wait', q, 0.5);
    ysp_timeline('off', q, 1);
    ysp_timeline('on', q, 2);
    ysp_timeline('trigger', q, 12);
    ysp_timeline('to', q, 3, 0.5, 'duration', 0.1, 'ease', 'cosine');
    ysp_timeline('wait', q, 0.6);
    ysp_timeline('then', q, 3, 0, 'duration', 0.1, 'ease', 'cosine');
    ysp_timeline('off', q, 2);
    ysp_timeline('release', q);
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

function R = play(h, on, per, index0, n)
    if nargin < 5, n = 90; end
    R.v = []; R.f = []; R.k = []; R.r = [];
    for i = 0:n - 1
        [v, ev, f] = ysp_timeline('evaluate', h, on(i), per, index0 + i);
        R.v(end + 1, :) = v;
        R.f(end + 1, :) = f(:)';
        for e = ev'
            R.k(end + 1, :) = [i, e.kind, e.code, e.target, e.frame - index0];
            R.r(end + 1, 1) = e.residual_ns;
        end
    end
end

function check(cond, msg, varargin)
    global YSP_TL_CHECKS %#ok<GVMIS>
    YSP_TL_CHECKS = YSP_TL_CHECKS + 1;
    if ~cond
        error('test_mex_timeline:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_TL_CHECKS %#ok<GVMIS>
    YSP_TL_CHECKS = YSP_TL_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_timeline:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_timeline:fail', 'FAIL: expected %s, nothing was raised', id);
end
