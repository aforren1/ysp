# Adaptive psychophysical methods: ysp/stair.h, ysp/quest.h, ysp/aep.h

Status: **implemented and compared.** ysp/stair.h 0.1.2, ysp/quest.h
0.5.2, ysp/aep.h 0.14.0, and the pump in ysp/rt.h 0.4.0 that their async
layers use. Each header has a Python package under `bindings/python/` and a
MEX function under `bindings/mex/`. All are registered in `CMakeLists.txt`,
with self-checking tests under `tests/adapt/` that ctest runs, and CI runs
them under sanitizers. Each header's LIMITS section says what is not
done or not verified. The comparisons with PsychoPy, questplus, AEPsych, mQUESTPlus,
Palamedes and Watson's own QUEST+ notebook are done, and
[Verification](#verification) records them. This page records why the APIs
look the way they do, what each header takes from the existing toolboxes,
what it leaves out, and what the measurements decided. The headers
themselves say what they do.

## Goals

- The three families of adaptive procedure a rig needs, each in one header:
  nonparametric (staircases), parametric Bayesian on a grid (QUEST+ and its
  special cases), and nonparametric / semiparametric Bayesian with a
  Gaussian process (the AEPsych subset).
- The same shape as the transport headers: one file, a caller-owned handle,
  a zero-initialized `desc` for defaults, `open` returns `bool` and writes
  the one message buffer, everything else returns a value or a code.
- One loop shape across all three, so an experiment can swap procedures
  without changing its trial code: `next`, `update`, `done`, an estimate.
- No allocation after open, and none at all for the staircase. The
  QUEST+ table and the GP matrices are sized by `*_memory_size(desc)` and
  taken once, from the caller's buffer or from one `malloc`.
- Deterministic by default. The same desc and the same history give the
  same proposals. No header owns or seeds a random number generator. Where
  randomness helps (a tie, a random stimulus subset, a random acquisition,
  a simulated observer) the caller lends a generator through a `desc.rng`
  callback or passes a uniform variate in, so a run is reproducible from
  the caller's seed.
- Multi-outcome throughout. A trial's outcome is an index in `0..K-1` in
  `ysp/quest.h` and `ysp/aep.h`, not a bool, so a confidence rating, a
  "less / same / more" judgment, a which-interval response, or a
  continuous setting is a configuration and not a different library.
- A quick, pretty good answer. These headers run during the experiment,
  and their job is the next trial and a serviceable estimate, not the
  number that goes into the analysis; the history they hand out is for
  that. So precision is a design variable, decided by measurement: where a
  float or a 16-bit table buys real speed at an accuracy cost the estimate
  cannot see, it is the default, and the header states the cost.
- Honest cost. Every header states its per-trial operation count and the
  example that measures it, in the style of `ysp/rt.h`'s timing claims.
- One frame. A trial's `next` plus `update` should fit inside one display
  frame, 16 ms, so experiment code calls them between trials with no thread
  and no pacing. Where a configuration cannot, the header says so with a
  measured number and names the knob that brings it back under; see
  [Frame budget](#frame-budget).

## Non-goals

- Fitting. A psychometric function fit with confidence intervals (psignifit,
  Palamedes `PAL_PFML_Fit`, mQUESTPlus `qpFit`) is an offline job on the
  history the headers hand out. `ysp/quest.h` reports posterior summaries
  on its grid and nothing off it.
- Interleaving, blocking, randomization of staircases. PsychoPy's
  `MultiStairHandler` is a loop over handles; the caller writes it.
- PEST (Taylor & Creelman 1967), SIAM (Kaernbach 1990), UML (Shen &
  Richards 2012), MOBS, and the running-fit method (`PAL_AMRF`). Each is
  a page of rules with its own edge cases and none is in wide use in the
  target labs. PEST in particular is decided against: it survives only as
  a deprecated Palamedes function. The staircase header has room for a
  `rule` enum entry if one becomes needed.
- Variational inference, gradient-optimized acquisition over a continuous
  domain, and monotonic rejection sampling. AEPsych has these on top of
  PyTorch; the header takes what does not need an optimizer and an autodiff
  engine. Monotonic projection needs neither, so `ysp/aep.h` has it
  (`desc.monotone_dims`).
  See [what ysp/aep.h leaves out](#what-yspaeph-leaves-out-of-aepsych-and-why).
- Threads inside the method headers. `next`, `update` and the fits are
  pure functions on a handle, and the headers include nothing. Running
  them on another thread is a separate, opt-in layer; see
  [Inference on a thread](#inference-on-a-thread).

## Prior art, and what each header takes

| Method | Where it exists | Header | What is taken |
|---|---|---|---|
| Transformed up/down (Levitt 1971) | PsychoPy `StairHandler`; Palamedes `PAL_AMUD`; every lab's own | ysp/stair.h | PsychoPy's step schedule per reversal, `applyInitialRule`, `nUp`/`nDown`; Palamedes' separate up/down step sizes and `stopCriterion` trials-or-reversals; both count the level before the turn as the reversal level |
| Weighted up/down (Kaernbach 1991) | Palamedes `PAL_AMUD` (via step sizes) | ysp/stair.h | `step_down_scale`, with `yst_weighted_scale(p)` so the caller states a target p instead of a ratio |
| Accelerated stochastic approximation (Kesten 1958) | Palamedes; Treutwein 1995 review | ysp/stair.h | The rule as Treutwein states it; the step shrinks with reversals, no schedule |
| QUEST (Watson & Pelli 1983) | Psychtoolbox `QuestCreate`/`QuestUpdate`/`QuestQuantile`/`QuestMean`/`QuestMode`; PsychoPy `QuestHandler` (a port) | ysp/quest.h | The placement rule (`YQST_SELECT_QUANTILE`, `MEAN`, `MODE`), the Gaussian prior on log threshold (`yqst_prior_normal`), the log-Weibull (`YQST_PF_GUMBEL`), fixed beta/delta/gamma as one-point axes |
| Psi (Kontsevich & Tyler 1999), Psi-marginal (Prins 2013) | Palamedes `PAL_AMPM`; PsychoPy `PsiHandler` | ysp/quest.h | Threshold and slope free, entropy selection; nuisance axes marginalized out of the selection entropy |
| QUEST+ (Watson 2017) | mQUESTPlus (MATLAB); questplus (Python); PsychoPy `QuestPlusHandler` (wraps questplus) | ysp/quest.h | The whole model: product grids, K outcomes, a psychometric function callback, expected-entropy selection with optional marginalization, precomputed likelihood table; the same grid layout (last axis fastest) so mQUESTPlus' examples reproduce cell by cell |
| Quick CSF (Lesmes et al. 2010) | qCSF MATLAB; AEPsych has no equivalent | ysp/quest.h | A `YQST_PF_CUSTOM` example, not a built-in: the model is four parameters and a formula |
| GP classifier for psychophysics (Owen et al. 2021) | AEPsych `GPClassificationModel` | ysp/aep.h | Probit GP over a box, RBF-ARD kernel, Sobol init phase (Halton here), LSE / BALV / BALD acquisitions on a candidate set, hyperparameter fitting by marginal likelihood |
| Semiparametric model (Keeley et al. 2023) | AEPsych `SemiParametricGPModel`, `HadamardSemiPModel` | ysp/aep.h | The linear-in-intensity latent as a kernel: `k_a(c,c') + x x' k_b(c,c')`. Keeley's positive slope constraint is not taken; see below |
| Look-ahead LSE acquisitions (Letham et al. 2022) | AEPsych `EAVC`, `LocalMI` | ysp/aep.h | The rank-one look-ahead posterior on the candidate set, as Letham et al. construct it; `GlobalMI` is not taken |
| Ordinal outcomes | AEPsych `OrdinalLikelihood` | ysp/aep.h | Cumulative-link likelihood with K - 1 cutpoints as hyperparameters |
| Continuous outcomes | AEPsych `GaussianLikelihood` | ysp/aep.h | Exact GP regression with a noise hyperparameter, same acquisitions on E[y] |
| Categorical outcomes (unordered) | none in AEPsych; Rasmussen & Williams sec. 3.5 | ysp/aep.h | K latents with a shared kernel, softmax likelihood, Laplace per R&W |

Palamedes' MATLAB `PAL_AM*` family and PsychoPy's handlers are the two
reference implementations for staircase semantics because they document
their edge cases (which reversal counts, when the schedule advances, what
happens at a limit). mQUESTPlus is the reference for QUEST+ because Watson
wrote it alongside the paper and it ships the paper's examples as tests.
AEPsych is the reference for the GP methods; its `tests/` directory has the
synthetic observers and the expected accuracy curves.

## Decisions

The table lists the options that a measurement decided: kept, reversed
or never taken. The sections after it give the reasoning.

| Option | Measured | Decision |
|---|---|---|
| ysp/stair.h: reset the opposite-direction counter on every response. Palamedes' `PAL_AMUD` keeps it across a response that causes no step | Replay against `PAL_AMUD` (MATLAB R2023a, fixed 80-trial sequences): identical tracks whenever `n_up` or `n_down` is 1 ([Results](#results)) | Reset on every response. The manual states the difference |
| ysp/stair.h: the trial that causes a reversal steps by the new size (PsychoPy's order). Palamedes applies a step that the caller changes one trial later | Replay against PsychoPy's `StairHandler`, seven configurations: no proposal differs ([Results](#results)) | The new size, as in PsychoPy |
| ysp/quest.h: one logarithm per table cell (the expected entropy as written) | 8 ns per cell, against about 1 ns for the decomposition with a tabulated cell-entropy row; a Psi-marginal selection 6.3 ms against 0.95 ms (i7-1360P, WSL2, gcc -O2; [section](#no-per-cell-logarithm-and-no-intrinsics)) | The decomposition. The row costs S x P floats, 50% more table at K = 2 |
| ysp/quest.h: the table as `L[s][k][theta]`, nuisance axes slowest | Part of the same change: every sweep is a contiguous dot product ([section](#no-per-cell-logarithm-and-no-intrinsics)) | Kept. The public index order does not change |
| ysp/quest.h: SIMD intrinsics | A sweep of the same bytes with no arithmetic runs at the same speed; `-mavx2 -mfma` changes nothing (same laptop) | No intrinsics |
| ysp/quest.h: a float posterior and float accumulators | 1.06 to 1.17x faster at `-O2`, 1.34 to 1.48x at `-O3`, 0.87 to 0.89x under `no_table` (same laptop, one core, Psi-marginal grid); no selection changed in 90 simulated trials | Removed: double. The header's PRECISION section has the numbers |
| ysp/quest.h: an IEEE half (binary16) table | Arena 4.89 MB to 2.73 MB, and 2 to 8x slower (a selection 1.3 ms to 11 to 14 ms); with F16C about 2.2x slower | Removed: the float table stays |
| ysp/quest.h: a float table, double everything else | Posteriors within 4.3e-7 of mQUESTPlus and 6.8e-8 of questplus on the paper's examples ([section](#float-table-double-everything-else)) | Kept |
| ysp/quest.h: a batch model callback, `pf_batch`, beside the per-cell `pf_fn` | `examples/quest/qcsf.c`: 140 calls instead of 156,800; the two tables are equal bit for bit ([section](#custom-models-a-batch-callback-in-quest-none-in-the-gp-header)) | Both. A binding uses `pf_batch` |
| ysp/quest.h: ties go to the lowest index within `desc.tie_tolerance`. mQUESTPlus takes the strict argmin | Against mQUESTPlus, 32 of 424 selections tie within 6.9e-10 bits, and the two pick the same stimulus in all 32 ([section](#ties-are-a-desc-field)) | Lowest index is the default |
| ysp/quest.h: a snapshot holds the posterior, not the table | Psi-marginal grid after 100 trials: 149 KB. A resume rebuilds the table, 24 to 38 ms, as an open does | The posterior. Under `no_table` a load takes about 1 ms |
| ysp/aep.h: weak priors on the hyperparameters (a MAP fit), not type-II maximum likelihood | Metabolic phenotype, beta 2, LSE: threshold error 3.14 against 1.98 dB, output scale at its bound in 20 of 20 runs against 0 ([section](#a-posterior-for-the-hyperparameters-not-a-likelihood), [numbers](#the-weak-priors)) | Priors on. `desc.no_hyper_prior` turns them off |
| ysp/aep.h: a prior on the GP model's mean, sd 0.7 | sd none, 2, 1, 0.7, 0.5 on novel discrimination, EAVC, 100 replications: 21.9, 19.7, 5.9, 2.7, 2.9 columns of 30 with no crossing ([numbers](#the-weak-priors)) | sd 0.7 on the discrete likelihoods |
| ysp/aep.h: a normal prior on the psychometric model's mean log-slope, sd 1 | Without it `mean_g` runs to its ceiling at trial 5; sd 1.5 still runs away in 2 LSE runs of 5; sd 1 and 0.5 in none ([numbers](#the-weak-priors)) | Required in practice; sd 1 |
| ysp/aep.h: the log-slope output-scale prior's center, 1, 0.5 or 0.3 | Sensory, beta 2, BALV: worst replication 11.6, 26.4 and 2.6 dB ([numbers](#the-weak-priors)) | 0.3 |
| ysp/aep.h: a looser `mean_g` prior, to recover the true slope | Every setting that lifts the fitted slope above 0.6 of the truth reopens the LSE tail (worst replications 7 to 18 dB); the band error does not move ([numbers](#the-weak-priors)) | The prior stays; the fitted slope is about half the true one |
| ysp/aep.h: the output-scale prior's center, 1, 3 or AEPsych's box on [1, 4] | 3 and the box cut the trial-25 field error by a third; 3 ends on the ceiling in 39 of 40 runs, and the box is worse late on the audiogram (0.088 against 0.077, LSE) ([numbers](#the-weak-priors)) | Centered at 1. Fix the scale at 4 for a better early field |
| ysp/aep.h: exact Newton steps in the psychometric model's mode search | Half the steps, but about 10 preconditioned CG iterations each; the session 1.7 times slower at N of 50 to 150 ([section](#gauss-newton-not-exact-newton-in-the-psychometric-model)) | Reverted: Gauss-Newton |
| ysp/aep.h: the psychometric model's hyperparameter gradient, analytic (one CG adjoint solve) or central differences | Fits cost 2.7 to 5.7 ms a trial against 16 to 20 (audiometric benchmark, fits every 20 trials) | Analytic; differences only when the adjoint solve breaks down |
| ysp/aep.h: inexact Newton in `fit_pcg` (solve to 1e-3 of the last step) | A third fewer CG iterations, but on ten audiogram sessions the psychometric fits stopped 0.38 nats lower ([section](#conjugate-gradients-in-a-fit)) | Dropped |
| ysp/aep.h: an estimate of log\|B\| (stochastic Lanczos, Hutchinson) in place of a factorization | 54% (GP) and 70% (psychometric) of the line-search decisions are within 1e-3 nats ([section](#conjugate-gradients-in-a-fit)) | Not taken: one factorization ends every evaluation |
| ysp/aep.h: `fit_pcg` on by default | GP fit 6.9 against 3.4 s, psychometric fit 168 against 43 s (6-D data, 500 trials), but a psychometric fit can end at another point of its lengthscale ridge (log marginal -68.503 against -68.500) | Off by default |
| ysp/aep.h: the explicit B^-1 of the gradient walks rows, not columns | 44 against 118 ms at N = 500, the same bits ([section](#conjugate-gradients-in-a-fit)) | Rows |
| ysp/aep.h: conjugate-gradient Newton steps in an update (`pcg_threshold`) | 15, 130 and 1170 ms at N = 512, 1024 and 2048 against 34, 340 and 3860 factored; the crossover is near N = 100 ([section](#the-linear-algebra-in-yspaeph)) | On above 512 trials, so never at the default `YAEP_MAX_TRIALS` |
| ysp/aep.h: EAVC's normal cdf as a rational approximation, and a sum over the change in volume | Scoring loop at M = 256: 3.5 to 3.9 ms against 6 to 16 ms with erfc; a whole EAVC `yaep_next()` 9 against 15 ms at N = 100 ([section](#the-linear-algebra-in-yspaeph)) | Kept. Predictions and thresholds still use erfc |
| ysp/aep.h: a float build (`YAEP_REAL`) as the default | Halves the matrices; 6000 updates 41.0 s against 42.3 s in double ([section](#the-linear-algebra-in-yspaeph)) | Double stays the default |
| ysp/aep.h: EAVC's volume as the expected count of candidates above the level, not the count of candidates whose mean is above it | The count is integer-valued and pins the acquisition to one stimulus as soon as no candidate can flip | The expected count |
| ysp/aep.h: a Halton fallback when the scores are flat or one candidate wins 3 trials running | SEMIP with LSE: without it the threshold error froze at 23.4 dB, identical across 20 seeds; with it and the priors, 8.1 dB ([section](#the-semiparametric-kernel-has-a-domain)) | Kept |
| ysp/aep.h: a fallback to the best candidate not yet visited | SEMIP with LSE 13.9 to 9.8 dB, but SEMIP with BALV 2.7 to 5.3 and RBF with LSE 1.7 to 2.3 ([section](#the-acquisition-guards)) | Not taken |
| ysp/aep.h: EAVC falls back to the LSE straddle when its expected level set is empty or full | Novel discrimination: columns with no crossing 21.9 to 12.2 of 30 | Kept |
| ysp/aep.h: undo a scheduled fit that reclassifies more than 5% of the candidates after one that reclassified under 2% | 1440 scheduled fits: undoes 8 of the 9 fits that cost more than 3 dB, and none that gained more than 1 dB ([section](#the-acquisition-guards)) | Kept, for the GP model |
| ysp/aep.h: the same guard for the psychometric model | At the fit behind one of its tails, 4.8% of the candidates flip, under the 5% trigger ([section](#the-acquisition-guards)) | Not extended |
| ysp/aep.h: a coarser candidate set as a regularizer | With the priors the finer set wins: 1.46 dB on 15 x 25 against 1.98 dB on 11 x 21 ([section](#a-posterior-for-the-hyperparameters-not-a-likelihood)) | The candidate count is a cost knob only |
| ysp/aep.h: `refine_steps` on by default | 2 rounds take the threshold error down by a quarter to a third and the field error up by about as much ([Results](#results)) | Off (0) by default; set 2 for a threshold |
| ysp/aep.h: the monotonic projection on by default | Helps LSE by 13%, but on the 2-D CSF it makes MAE(p) 0.086 to 0.092 and five replications worse ([section](#monotonic-projection)) | Opt-in |
| ysp/aep.h: integer and categorical dimension kinds | Threshold RMSE 0.024 against 0.047 for CONTINUOUS coding at 80 trials ([section](#dimension-kinds)) | Kept |
| ysp/aep.h: a steep observer through the SEMIP kernel | 6.1 to 9.0 dB against 1.98 dB for the RBF kernel on the audiogram ([section](#the-semiparametric-kernel-has-a-domain)) | SEMIP does not change; `YAEP_MODEL_PSYCHOMETRIC` is the model for it ([section](#the-transition-band-needs-keeleys-model-not-a-kernel-trick)) |
| ysp/aep.h: Laplace, not variational inference | Fitted to the same trials as AEPsych, the fields differ by 0.016 and the threshold curves by 0.14 dB ([section](#laplace-not-variational-in-yspaeph)) | Laplace |

### Three headers, not one

A staircase is two hundred lines with no heap. QUEST+ is a table and a
posterior. The GP header is dense linear algebra with a Cholesky in the
loop. A user who wants a 3-down-1-up should not copy a Cholesky, and the
convention that a header `#include`s nothing but `ysp/rt.h` means the
psychometric function catalog cannot be shared. The catalog is five
formulas; `ysp/quest.h` carries it and `ysp/aep.h` does not need it (its
psychometric function is the link). Nothing is duplicated.

The cost is three prefixes to remember (`yst_`, `yqst_`, `yaep_`) and
three copies of the `next`/`update`/`done` convention in three manuals. The
convention is stated once, here, and each manual points at the others.

### No ysp/rt.h dependency

These headers do no I/O and take no timestamps. A caller who wants to know
how long `yaep_update` took brackets it with `yrt_now_ns` in their own
code; the header does not pretend to a timing claim it cannot make.
`YSP_THREADS_<name>` is `OFF` in the registry. The one exception is the
opt-in async layer of `ysp/quest.h` and `ysp/aep.h`, which includes
`ysp/rt.h`; `YSP_ASYNC_<name>` builds their compile check and test a second
time with it on.

### `next` and `update` are separate, and `update` takes the stimulus shown

Every toolbox gets this partly wrong. PsychoPy's `StairHandler` records the
intensity it proposed, not the one shown, so a display that quantized it
records a fiction. Psychtoolbox `QuestUpdate` takes the intensity shown,
which is right, but `QuestQuantile` is stateless so the two cannot be told
apart afterward. Here `next` proposes, `update` records what was shown next
to what was proposed, and the rule steps from its own proposal (staircase)
or updates from the shown value (QUEST+, GP; off-grid values evaluate the
model rather than reading the table). The history holds both, so an
analysis can see the quantization.

### Stimuli by index in ysp/quest.h

`yqst_next` returns a grid index, not a value, because the likelihood table
is indexed and an index is what `yqst_update` needs to read one row of it.
`yqst_stim_value` converts; `yqst_update_values` accepts a value for the
off-grid case at a cost of P callback evaluations. A stimulus struct with
both would have forced every caller to carry `YQST_MAX_STIM_DIMS` doubles
per trial.

### Multi-outcome in both Bayesian headers

Binary outcomes are the psychophysics of 1983. A rating scale gives
several times the information of a yes/no per trial (Klein 2001), a
which-interval response tells the model which distractor won, and a
matching task has no binary outcome at all. `ysp/quest.h` has always been
multi-outcome: the psychometric function callback fills K probabilities
per cell and the selection entropy sums over K. `ysp/aep.h` gets four
likelihoods:

| Likelihood | Latents | Inference | Outcome type |
|---|---|---|---|
| Bernoulli | 1 | Laplace | `int` in {0, 1} |
| Ordinal (cumulative link, K - 1 cutpoints) | 1 | Laplace | `int` in 0..K-1 |
| Categorical (softmax) | K | Laplace, block structure per R&W sec. 3.5 | `int` in 0..K-1 |
| Gaussian | 1 | exact | `double` via `yaep_update_real` |

The level-set acquisitions and `yaep_threshold` need a scalar target
quantity, which each likelihood defines: `P(y = 1)`, `P(y >= k*)`,
`P(y = k*)`, or `E[y]`. BALD is defined for all four without change. The
one approximation is under categorical, where BALV, BALD and the
look-aheads score each class latent one-against-the-rest and sum, because
the exact expectation over K coupled latents is a K-dimensional integral.
That approximation is not checked yet. The check is a Monte Carlo score
through `desc.rng`; if the disagreement matters, the Monte Carlo score
becomes an option. See [Open items](#open-items).

Ordinal cutpoints are hyperparameters. With a free mean they are not
identifiable, so the first cutpoint is pinned to zero when fitting. That
keeps `hyperparams.mean` meaningful across likelihoods.

### Ties are a desc field

Expected-entropy ties are real: stimuli far from the posterior mass have
expected entropies equal to more digits than a tolerance can separate, so
the argmin is a set early in a run and at the grid edges. The rule that
resolves the set is set at open (`yqst_desc.tiebreak`), applied every
trial, and recorded in the history through the proposal. Three
deterministic rules (lowest index, nearest the last stimulus, alternate
ends) and one random rule that needs the caller's generator. The default
stays lowest-index because it is what every existing implementation does,
so verification against them is exact; the manual says it is biased.

The same `desc.rng` callback is what enables Watson's random stimulus
subset per trial (`yqst_desc.subset_size`), which is the recommended fix
for entropy selection sitting on one stimulus. The header never seeds
anything: the posterior is a function of the history alone, and the
proposals are a function of the history and the caller's seed.

### One allocation, sized in advance

`yqst_memory_size` and `yaep_memory_size` return the bytes a desc needs,
and `desc.memory` lets the caller provide them. Otherwise `open` calls
`YQST_MALLOC`/`YAEP_MALLOC` once. The staircase handle is fixed-size and
inline (`YST_MAX_TRIALS`). This follows `yrt_worker`, which owns no
heap, as far as a variable-size table allows.

### Custom models: a batch callback in QUEST+, none in the GP header

A QUEST+ model is evaluated once per cell at open, S x P times, and never
again while the table stands. In C a per-cell callback is fine. Through a
binding it is not: a Python call costs microseconds, so a Psi-marginal grid
takes seconds at open and a CSF grid takes minutes. questplus (Python)
avoids this by evaluating the model as one broadcast array expression, and
`ysp/quest.h` gets the same shape as a second entry point, `pf_batch`:
one call with the stimulus and parameter grids in, the whole S x P x K
table out. A binding wraps a NumPy-vectorized callable in it with no
per-cell overhead, and refuses `no_table` with a callable, since that
would be one full-table call per trial.

The GP header has no custom likelihood. A likelihood there must supply
log p(y | f) with two derivatives, be log-concave for the Newton iteration
to be safe, and be integrable against a Gaussian for every acquisition;
the header would call it N times per Newton step and 20 K M times per
selection, which is past the frame budget for any binding. The modeling
freedom of a GP is in the kernel and the latent, not the link, and the
thing people actually want from a custom likelihood, a floor and a
ceiling on a 2AFC, is two desc fields (`guess`, `lapse`) on the built-in
Bernoulli and ordinal links. A batch kernel callback (`K(X, X')` in one
call) is the extension point worth adding. It is not implemented.

### No per-cell logarithm, and no intrinsics

The v0.1 implementation took a logarithm per table cell and ran at 8 ns
per cell. Two changes brought the joint path to about 1 ns per cell,
measured, and the marginal path to the same:

- The expected posterior entropy decomposes as
  `H(theta) - H(y | s) + sum_theta post(theta) h[s][theta]`, where
  `h[s][theta]` is the outcome entropy of one cell and depends on the table
  alone. Tabulated once at open (S x P floats), it turns a selection into
  contiguous multiply-adds plus S x K logarithms. The marginalized path
  cannot use it (its conditional entropy depends on the posterior over the
  nuisance axes) and does not pay for it.
- The table is stored `L[s][k][theta]` with theta fastest, and the
  parameter axes are permuted internally so the nuisance axes are slowest.
  Every accumulation is then a contiguous dot product written with four
  independent accumulators, which gcc at -O3 and MSVC at /O2 vectorize
  without fast-math. The public index order is unchanged; the posterior is
  permuted back at the boundary.

Explicit SIMD intrinsics were then measured to be worthless: a probe that
sweeps the same bytes with no arithmetic runs at the same speed, and
building with `-mavx2 -mfma` changes nothing. The header has no intrinsics
and says why.

Two precision experiments followed, both measured against the double
build and both removed (the header's PRECISION section keeps the numbers,
since the code is gone). A float posterior with float accumulators buys
1.1x at the documented `-O2` build and 1.3 to 1.5x at `-O3`, on
selections that already fit the frame budget more than ten times over,
and it was slower on the one configuration that misses the budget
(`no_table`). A 16-bit likelihood table halves the arena and runs 2 to 3x
slower, even with the F16C hardware conversion, because the conversion
per element costs more than the bandwidth it saves. The sweep is balanced
between bytes moved and work per byte, so neither lever moves it far.
The QUEST+ header stays double throughout, with the float table, and
`subset_size` remains the knob that divides the cost.

### Float table, double everything else

The QUEST+ likelihood table is the only large object and it is read once
per trial, front to back. Storing it as `float` halves the bytes moved per
`next`, which is the whole cost of `next`. Every accumulation is `double`
and the posterior is `double`, so the seven digits of a float likelihood
are lost into a renormalized posterior every trial and never compound.
mQUESTPlus and questplus use double throughout. On the paper's examples
the largest difference in posterior mass is 4.3e-7 against mQUESTPlus and
6.8e-8 against questplus, which is the float table.

### The linear algebra in ysp/aep.h

Four places where the naive cost is not the right cost.

- **Look-ahead posteriors are rank-one updates.** EAVC and localMI need
  the posterior at every candidate after one more observation at each
  candidate. With the Laplace Hessian W frozen at its current value, the
  posterior covariance after adding a point is the current one minus a
  rank-one term (Woodbury on one new row). So one M x M posterior
  covariance among the candidates, O(M^2 N) to build once per trial,
  gives every look-ahead variance in O(M^2) total. Letham et al. 2022
  construct their acquisitions on exactly this, which is why they are
  practical in AEPsych; the header does the same. Cost of freezing W: a
  one-trial Newton step's worth of approximation, which the warm-started
  refit already accepts.
- **Hyperparameter gradients are analytic.** The Laplace marginal
  likelihood has a closed-form gradient in the hyperparameters, including
  the implicit dependence through the mode (Rasmussen & Williams sec.
  5.5.1, eqs. 5.22 to 5.24). One evaluation is one Laplace refit plus
  O(N^2) per hyperparameter, and gradient ascent with a backtracking line
  search converges in 10 to 30 evaluations. The v0.0 spec's coordinate
  grid search would have been hundreds. The kernel derivatives for RBF-ARD
  and for the semiparametric composite are a few lines each.
- **The kernel Cholesky grows; the Laplace factor does not.** Under the
  Gaussian likelihood the posterior needs only the Cholesky of K + noise,
  which gains one row per trial in O(N^2) (a triangular solve and a
  square root). Under a discrete likelihood the factor is of
  B = I + W^1/2 K W^1/2, and W changes in every entry every trial, so the
  factor is rebuilt each Newton step. That is the O(N^3) that sets the
  512-trial ceiling.
- **Past the ceiling: preconditioned conjugate gradients.** A Newton step
  solves one system in B. Solved by conjugate gradients with the PREVIOUS
  trial's factor as preconditioner, it converges in a handful of
  iterations because B changed by one row and a little in W, and each
  iteration is an O(N^2) matrix-vector product. That makes an update
  O(N^2) times a small constant and moves the ceiling to a few thousand
  trials, bounded by the N^2 memory of K. It is the technique GPyTorch is
  built on (Gardner et al. 2018) and the one Cunningham et al. 2008 used
  for Laplace point-process GPs. It came after the semantics were
  verified: `desc.pcg_threshold` (v0.11.0) for updates, measured at 15,
  130 and 1170 ms at N = 512, 1024 and 2048 against 34, 340 and 3860 ms
  factored, and `desc.fit_pcg` (v0.14.0, opt-in) for the fits. See
  [What AEPsych covers](#what-aepsych-covers-and-what-this-collection-did-about-it),
  item 6.

Inducing-point and Nyström approximations were considered and rejected:
they trade accuracy for scale at N far above any adaptive session, and
they add a second set of points to choose.

Two later measurements. The EAVC look-ahead as first written made
131,328 erfc calls per selection at M = 256 (a 20-node quadrature per
candidate pair), which is why MSVC's Release build missed the frame budget
at every N; the closed-form look-ahead needs one rational Phi per pair and
none of the quadrature, and the selection went from 15 to 9 ms at
N = 100. And a single-precision build (`YAEP_REAL`) halves the memory and
changes nothing else: the Laplace factor of B is well enough conditioned,
the accuracy numbers move within the trial noise, but the time is a wash
because every loop is scalar at -O2 and the matrices reach the same cache
level either way. Double stays the default; float is documented as the
memory-bound build, and the exact Gaussian path refuses it because it
factors the raw kernel matrix.

### A posterior for the hyperparameters, not a likelihood

Type-II maximum likelihood, the fit the spec asked for, interpolates its
own trials. The audiometric benchmark showed it as the default behavior,
not a corner: the output scale sat at its ceiling in 1580 of 1600 runs,
the log marginal likelihood was far above what 150 Bernoulli trials can
support, and raising the ceiling made it worse. It also explained two
response streams that came out bit-identical: a diffuse posterior with a
mean at its bound sends the level-set acquisition to the box edges, where
the observer is deterministic. The fix is weak log-normal priors on the
lengthscales (centered on the default, sd of log 1) and on the output
scales (centered on 1, sd of log 0.7), in the objective and in its
analytic gradient, with a desc switch to turn them off. Measured on the
metabolic phenotype at beta 2: threshold error 3.14 to 1.98 dB, bounds
hit 20 of 20 to 0, log marginal -20.6 to -58.7 nats. AEPsych puts gamma
priors on the lengthscales for the same reason; this is the same choice
in a different shape.

Two consequences were measured too. A coarser candidate set had looked
like a regularizer before the prior (halving LSE's error); after the prior
the finer set wins, so the candidate count is a cost knob and nothing
else. And a lengthscale at its UPPER bound is normal for a dimension with
no structure (a flat audiogram), so the manual no longer calls every bound
hit a warning.

### The semiparametric kernel has a domain

`yaep_next` now falls back to a Halton point when the acquisition
landscape is flat or the same candidate has won three trials running, which
un-freezes the failure the benchmark found (one identical result across 20
seeds). What it cannot fix is the model: with 140 dB of intensity and a
0.5 dB psychometric width, the intercept GP of `a(c) + b(c) x` must carry
tens of latent units and type-II fitting prefers an infinite slope to a
large intercept. With ceilings raised and the prior off it reaches 6 dB
where the RBF kernel reaches 2. The manual says so with the numbers and
names the way out, rescaling the intensity axis so the rise is of order
one. Keeley's positive-slope constraint would not have changed this.

### The transition band needs Keeley's model, not a kernel trick

Both libraries leave a mean absolute error of about 0.22 in the transition
band (true p between 0.05 and 0.95) of the audiogram: a stationary RBF
fits one lengthscale per axis, 30 to 40 dB in intensity, and the true rise
is 7 dB wide while the field is flat over 140 dB. Rescaling the intensity
axis does not help the RBF (ARD already scales it); input warping bends
the axis globally while the rise sits at a different intensity in every
context; a Gibbs kernel with a local lengthscale would need to know where
the threshold is. The model that represents the field is the
semiparametric one in Keeley et al.'s own form: two latent GPs over the
context, a threshold location m(c) in intensity units and a log-slope
g(c), with f = exp(g(c)) (x - m(c)). Any rise width at any location,
monotone in intensity by construction, the threshold curve a latent with
its own posterior sd, and no intercept-scale defect because m has the
box's units. It is Laplace over 2N latents with a 2 x 2 Hessian block per
trial, which is the categorical machinery with a different likelihood.
Added as `YAEP_MODEL_PSYCHOMETRIC` beside the existing kernels (v0.3.0),
so every earlier number reproduces. Two implementation facts: the exact
Hessian is indefinite wherever a residual is nonzero, so the Newton step
uses the Gauss-Newton W, which is rank one per trial and collapses the 2N
system to one N x N Cholesky; and a normal prior on the mean log-slope is
required, without it a separable early run drives the slope to its
ceiling at trial 5 and the acquisition never moves again.

Measured on the audiometric benchmark at 150 trials, 20 replications:
field error falls 3 to 6 times against the RBF (0.012 to 0.036 against
0.06 to 0.09), the transition band goes from 0.20 to 0.25 down to 0.16 to
0.19 at beta 2, and on the metabolic phenotype every acquisition beats
both the RBF and the staircase that was told the slope (1.4 to 1.9 dB
against 2.0 to 2.6). On the sensory phenotype the medians are competitive
but a few replications reach 7 to 12 dB: the threshold GP fits a
3.8-octave lengthscale across a 27 dB climb and the log-slope GP absorbs
the curvature by flattening the rise. The fix (v0.4.0) is the log-slope
output-scale prior centered at 0.3 rather than 1, since psychometric
slopes vary across context by tens of percent, not by factors of four:
the worst sensory replication falls from 11.6 to 5.6 dB and the metabolic
cells stay inside their intervals. (The first diagnosis, a long threshold
lengthscale, was wrong; it came from one dumped replication and the
manual says so.) The hyperparameter gradient is analytic, through one
adjoint solve by preconditioned CG on the true Hessian, and the fit costs
2.7 to 5.7 ms per trial against the GP model's 1.2; the Gauss-Newton mode
search's linear convergence is what remains, and an exact-Newton attempt
was measured slower and reverted. The look-ahead is rank one, not two,
because the Gauss-Newton W of one trial is rank one on its context's
(m, g), so EAVC and LOCALMI work on this model.

Final audiometric table, 150 trials, 20 replications, threshold MAE in
dB: on three of the four cells every acquisition on this model beats
both the RBF and the staircase that was told the slope (BALD 0.93 to
1.42 against the staircase's 2.06 to 2.60, worst replication 3.1 dB);
on sensory at beta 0.5 EAVC and LOCALMI match the staircase (1.98 and
2.05 against 1.90) and the per-point acquisitions do not. Field error is
0.007 to 0.033 against the RBF's 0.06 to 0.09. Through the binding on the
metabolic phenotype the model with EAVC reaches 1.26 +- 0.09 dB and a
field error of 0.012, against AEPsych's best of 1.29 dB and 0.18. The
fitted mean slope is about half the true one (0.22 to 0.31 per dB against
0.5), and that was measured to be the mean log-slope prior on purpose:
the Laplace marginal itself peaks at the true slope (0.51), the
Gauss-Newton approximation moves it by 0.1 nats, and every prior loose
enough to recover the slope reopens the LSE tail to 7 to 18 dB, because a
level-set acquisition places its trials where the slope is unidentified
and a fit with room to steepen does so into the flat tail. BALV, which
samples the field, recovers the slope under any prior. The band error
tracks the threshold error, not the slope (a model with the exact slope
and our threshold error scores the same band error), so the default stays
(v0.4.1, prior parameters as compile-time knobs).

### Laplace, not variational, in ysp/aep.h

AEPsych's model is a variational GP classifier fit by gradient descent on
the ELBO with inducing points. That is the right tool at ten thousand
trials with a GPU; it is not available in a dependency-free C header.
Laplace's approximation (Williams & Barber 1998) needs Newton's method on
an N-vector and a Cholesky per step, and for a probit likelihood on binary
psychophysical data with N in the low hundreds it is well studied: it
underestimates posterior variance where the posterior is skewed (few
trials, extreme stimuli), and its threshold estimates agree with EP and
MCMC well inside the trial-to-trial noise of the experiment (Nickisch &
Rasmussen 2008, Table 1 and Fig. 4). Measured against AEPsych on the
audiometric observer, with both models fitted from scratch to the same
trials and AEPsych's output scale fitted, the fields differ by 0.016 and
the threshold curves by 0.14 dB (see [Verification](#verification)).

### The semiparametric model is a kernel

Keeley et al. 2023 write the latent as `f(x, c) = k(c) (x - m(c))` with GP
priors on `k` and `m` and constrain `k > 0`. Expanding, `f = a(c) + b(c) x`
with `a = -k m`, `b = k`, and the sum of a GP over `c` and a GP over `c`
scaled by `x` has the kernel `k_a(c, c') + x x' k_b(c, c')`. That is a
plain GP with a composite kernel, so the Laplace machinery is unchanged
and the model costs one enum value. What is lost is the positivity of the
slope: `b(c)` is a GP and can go negative where data are thin. The manual
says how to detect that (`yaep_threshold_multi_cross`, a slope hyperparameter at
its bound). The positive-slope form is `YAEP_MODEL_PSYCHOMETRIC` (v0.3.0),
Laplace on the joint of a threshold GP and a log-slope GP; see
[The transition band needs Keeley's model](#the-transition-band-needs-keeleys-model-not-a-kernel-trick).

### Candidate set, not an optimizer

AEPsych optimizes the acquisition function with L-BFGS from a set of
starting points. The header scores a candidate set (a caller's list, a
product grid, or a Halton set) and takes the best. On a stimulus space a
display can only produce at discrete values this is the right answer; on a
continuous one the loss is a fraction of the candidate spacing, which is
smaller than the resolution of any threshold estimate at the trial counts
involved. The candidate set is also the search set for `yaep_threshold`
and the set the look-ahead volume is measured over, which is why the
look-ahead scores are defined on candidate indices rather than points.

### Halton, not Sobol

The init phase and the random acquisition need a low-discrepancy sequence.
Scrambled Sobol needs direction-number tables; Halton in eight dimensions
needs the first eight primes and a radical-inverse loop. The difference in
discrepancy is invisible at ten to twenty init trials.

### Gauss-Hermite, not Monte Carlo

AEPsych's `MCPosteriorVariance` and `BernoulliMCMutualInformation` draw
posterior samples. The expectations they need are one-dimensional integrals
of a link function against a Gaussian, so 20-node Gauss-Hermite quadrature
gives them to double precision with no random source and no variance from
run to run. The names `YAEP_ACQ_BALV` and `YAEP_ACQ_BALD` follow Houlsby
et al. 2011, which is what AEPsych's classes implement. The categorical
likelihood is the exception; see the multi-outcome decision above.

### What `ysp/aep.h` leaves out of AEPsych, and why

| AEPsych feature | Status | Reason |
|---|---|---|
| Variational inference, inducing points | not taken | needs an optimizer and autodiff; Laplace with conjugate-gradient Newton steps covers N to 2048 |
| `MonotonicRejectionGP` | not taken | rejection sampling needs a random source; the psychometric model is monotone by construction |
| Monotonic projection of the posterior mean | taken | `desc.monotone_dims` (v0.10.0), opt-in |
| `EAVC`, `LocalMI` (look-ahead) | taken | rank-one look-ahead on the candidate set, O(M^2) per trial after an O(M^2 N) build |
| `GlobalMI` | not taken | needs the look-ahead at every candidate for every candidate's level-set membership, O(M^3); EAVC covers the use |
| Ordinal, Gaussian likelihoods | taken | see the multi-outcome decision |
| Categorical (softmax) likelihood | added | not in AEPsych; R&W sec. 3.5 |
| Pairwise / preference models | taken | `YAEP_LIK_PAIRWISE` (v0.8.0), a probit on the latent difference |
| Optimization acquisitions (UCB, EI, Thompson) | taken | `YAEP_ACQ_UCB`, `_EI`, `_THOMPSON` (v0.7.0) |
| Server, config files, strategies | not taken | the caller's experiment code is the strategy |
| Gamma priors on lengthscales, autodiff ELBO | replaced | weak log-normal priors, set at run time through `desc.priors`, and analytic marginal-likelihood gradients with bounds; a bound hit is reported |
| Sobol init | replaced | Halton |

## Measurements behind the ysp/aep.h defaults

The header manual states each default and what it costs. This section has
the studies that chose them. Unless a paragraph says otherwise, the
observer is the audiometric one of `examples/aep/audiometric.c` (Owen et
al. 2021, four phenotypes; see [Results](#results)), with 20 replications
of 150 trials on the same seeds. "The 1-D observer" is a simulated probit
observer with slope 8 and its 50% point at 0.40 on the box [0, 1].

### The audiometric benchmark

Pooled over the four phenotypes at trial 150, threshold error in dB at
beta 2, then at beta 0.5:

| Configuration | beta 2 | beta 0.5 |
|---|---|---|
| LOCALMI | 1.74 | 1.75 |
| LSE | 2.04 | 2.28 |
| EAVC | 2.14 | 2.03 |
| BALV | 3.76 | 3.40 |
| BALD | 5.66 | 5.28 |
| RANDOM | 5.42 | 5.45 |
| SEMIP with BALV | 3.41 | 3.46 |
| SEMIP with LSE | 8.05 | 8.14 |
| Eight interleaved staircases, given the frequencies and the psychometric width | 2.72 | 2.07 |

Field error MAE(p): BALV 0.0558 / 0.0621, the best of the nine in all
eight phenotype-by-beta cells, then EAVC 0.0668, BALD 0.0672, LOCALMI
0.0733, RANDOM 0.0763, LSE 0.0824. The staircase reads 0.0186, with beta
known for free. So the level-set acquisitions win the threshold and the
variance-based ones win the field, which is the paper's own finding. A
classical staircase that knows the frequencies and the width is still
competitive on both. Over all 1600 runs, `YAEP_ERR_NUMERIC` occurred 0
times and a multi-crossing threshold 0 times.

`YAEP_MODEL_PSYCHOMETRIC` ("semip2" in the example) against the RBF GP
and the staircase. Each cell is field MAE(p), band MAE(p), threshold
error in dB, the worst replication's threshold error, and ms a trial with
fits every 20 trials:

```
                 metabolic, beta 2              metabolic, beta 0.5
RBF LSE       .077 .213 1.98 +- .32 3.9  3   .083 .298 2.49 +- .32 4.9  3
RBF EAVC      .058 .204 1.98 +- .16 2.9  7   .056 .285 2.28 +- .15 2.7  7
semip2-lse    .013 .160 1.41 +- .12 2.0  9   .013 .302 1.54 +- .05 1.8  9
semip2-balv   .011 .153 1.28 +- .16 2.2 10   .011 .316 1.41 +- .08 1.9  8
semip2-bald   .008 .129 1.08 +- .09 1.7 11   .011 .316 1.42 +- .09 2.0 10
semip2-eavc   .011 .140 1.18 +- .11 2.0 24   .011 .264 1.25 +- .23 3.1 29
semip2-lmi    .011 .152 1.25 +- .07 1.6 11   .012 .321 1.44 +- .07 1.8 10
staircase     .017 .267 2.60 +- .22 3.5      .014 .322 2.06 +- .17 3.0

                 sensory, beta 2                sensory, beta 0.5
RBF LSE       .092 .249 1.77 +- .19 3.1  3   .092 .276 2.82 +- .21 3.2  3
RBF EAVC      .069 .216 2.14 +- .16 2.9  7   .078 .200 2.33 +- .20 3.2  7
semip2-lse    .016 .193 1.89 +- .20 2.8 11   .033 .230 2.89 +- .33 3.6  9
semip2-balv   .009 .156 1.16 +- .22 2.1  8   .030 .287 3.23 +- .82 5.9  7
semip2-bald   .007 .126 0.93 +- .14 1.6 11   .026 .295 3.18 +- .80 5.5 10
semip2-eavc   .009 .149 1.18 +- .22 2.6 25   .022 .204 1.98 +- .50 4.3 26
semip2-lmi    .013 .168 1.44 +- .20 2.2 12   .021 .240 2.05 +- .31 3.3 11
staircase     .018 .277 2.49 +- .31 3.5      .014 .539 1.90 +- .09 2.4
```

On three of the four cells every psychometric-model method beats the RBF
GP and the staircase (which is given the psychometric width) on
threshold: BALD 0.93 to 1.42 dB, EAVC 1.18 to 1.25, against 2.06 to 2.60
for the staircase and 1.77 to 2.49 for the RBF GP. The worst replication
there is 3.1 dB or less, and 5.9 dB over all four cells. Sensory at beta
0.5, a 27 dB climb in two octaves with a 2.6 dB rise, is the hard cell:
there EAVC (1.98 dB) and LOCALMI (2.05) match the staircase (1.90) and
beat both RBF methods, and the per-point acquisitions do not (2.9 to
3.2). The field error is 3 to 10 times smaller than the RBF GP's
everywhere, and 0.04 to 0.12 at trial 25 against 0.22 to 0.28. The band
error is under the RBF GP's at beta 2 (0.13 to 0.19 against 0.20 to
0.25). At beta 0.5 the band is about one grid point per column and
measures the threshold's location, not the model's shape; the staircase
given the true width scores 0.32 and 0.54 there. The cost is 8 to 11 ms a
trial for the per-point acquisitions and about 25 for EAVC, against 3 and
7 for the RBF GP. BALD is the best per-point acquisition on this model,
and EAVC the most robust overall.

### Gauss-Newton, not exact Newton, in the psychometric model

The Gauss-Newton mode search converges linearly: about 10 steps from a
warm start, where the GP model takes 2 to 4. Exact Newton steps near the
mode were measured, solved by conjugate gradients with the Gauss-Newton
posterior as the preconditioner. They halve the steps and the
factorizations, but the dropped term is large enough that the
preconditioned solve takes about 10 iterations. At N of 50 to 150 that
costs what the saved factorizations did, and the whole session was 1.7
times slower. Gauss-Newton stays.

### Dimension kinds

The field of `test_mixed` in `tests/adapt/aep_test.c`: a 3-level context
whose middle level is the far one, an integer context 0 to 4, LSE on a
21 x 3 x 5 grid with `refine_steps` 2, 20 streams. Threshold RMSE over
the 15 cells:

| Trials | 45 | 80 | 120 |
|---|---|---|---|
| GP, kinds | 0.041 | 0.024 | 0.024 |
| GP, both contexts CONTINUOUS | 0.066 | 0.047 | 0.035 |
| Psychometric model, kinds | 0.046 | 0.025 | 0.022 |

### Monotonic projection

Intensity masked, every phenotype at beta 2. Pooled threshold error in dB
at trials 25 / 50 / 100 / 150, and MAE(p) at trial 150:

| Acquisition | Threshold error, dB | MAE(p) |
|---|---|---|
| lse | 9.43 / 4.24 / 2.47 / 2.05 | 0.0764 |
| lse-mono | 7.81 / 3.90 / 2.20 / 1.79 | 0.0731 |
| eavc | 10.53 / 5.12 / 2.81 / 2.07 | 0.0617 |
| eavc-mono | 10.72 / 4.98 / 2.50 / 1.96 | 0.0596 |
| bald | 19.69 / 11.93 / 7.29 / 5.88 | 0.0660 |
| bald-mono | the same thresholds | 0.0636 |

The projection helps LSE most (13% less threshold error at trial 150,
17% at trial 25), because its straddle reads the mean directly, and a
dip in the mean is a false level-set crossing that it samples. EAVC gains
3 to 11% from trial 50 on and nothing before. BALD's proposals do not
read the mean, so its thresholds do not change, and only the reported
field improves, by up to 4%. The price is a few more fits at the
output-scale ceiling (2 and 5 runs of 80 for lse-mono and eavc-mono,
against 0 and 1) and, under EAVC, about 8% more time a trial.

The projection is opt-in. On the 2-D CSF problem of
`tests/compare/methods_compare.py` (GP model, EAVC, 20 replications) it
takes the mean threshold error from 1.65 to 1.58 dB and the worst from
6.99 to 2.51 dB, but MAE(p) from 0.086 to 0.092, and five replications
get worse (three by 1 to 1.5 dB).

### The weak priors

**What they buy.** On the metabolic phenotype at beta 2 with the
level-set acquisition (priors off, then on): the threshold error at trial
150 falls from 3.14 +- 0.30 dB to 1.98 +- 0.32 dB and the surface error
from 0.115 to 0.077. The output scale sits on its upper bound in 20 runs
of 20 without the priors and in none with them. The Laplace log marginal
likelihood goes from -20.6 to -58.7 nats, where 150 binary trials at a
75% level cannot honestly beat about -84. The early surface error is the
one thing that is worse with the priors (0.256 with them against 0.153
without at trial 25):
a conservative fit starts further from the truth and ends closer. Pooled
over the four phenotypes, LSE is 3.20 / 3.07 dB (beta 2 / 0.5) without
them and BALD 8.48 / 8.91, against 2.04 / 2.28 and 5.66 / 5.28 with them,
and the output scale sits at a bound in 1580 of 1600 runs without them
and in 130 with them (all in the BALV, LOCALMI or beta 0.5 cells, where
the latent really is steep). On the 1-D observer the priors cut the mean
absolute threshold error of LSE from 0.050 to 0.011 and of BALD from
0.043 to 0.037 over eight streams, and without them two of the eight
streams collapse onto a diffuse fit whose threshold is 0.14 out.

**The mean prior's sd.** A run whose responses are mostly one way sends
the GP model's mean to its bound of 5 when nothing stops it. On AEPsych's
novel discrimination function (p has a floor of 0.5 at the bottom edge
and rises steeply, so most responses are yes), the model then calls the
whole box above the 0.75 level and most columns lose their crossing.
Measured with 100 replications of 150 EAVC trials. The columns are the
prior's sd, then the columns of 30 with no crossing, the runs with more
than half missing, the threshold error and the fitted mean:

| sd | No-crossing columns | Runs over half missing | Threshold error | Fitted mean |
|---|---|---|---|---|
| none | 21.9 | 81 | 0.081 | 3.33 |
| 2 | 19.7 | 70 | 0.083 | 2.51 |
| 1 | 5.9 | 17 | 0.062 | 1.20 |
| 0.7 | 2.7 | 7 | 0.054 | 0.63 |
| 0.5 | 2.9 | 5 | 0.052 | 0.33 |

Under LSE the same five give 3.0, 1.4 and 0.3 to 0.7 columns. 0.7 is the
default. On `tests/compare/methods_compare.py`'s eleven 2-D problems (the
eight audiograms, novel detection and discrimination, the CSF), 20
replications each, it changes no GP threshold error by more than the
spread between replications, except novel discrimination under EAVC
(21.9 columns without a crossing to 1.2) and the CSF (1.5 to 1.9 such
columns to 0.1 to 0.9). The prior also holds a floor that swallows the
mean: with guess 0.5, a first fit on data at the floor rate (5 yes of 10
on the 6-D contrast sensitivity problem, csf6 replication 4) has its
likelihood maximum at p = 0.5 everywhere and the mean at its lower bound,
where the gradient in the mean vanishes. Without the prior the model
stays there for 300 trials, log marginal 300 ln 0.5. With it the mean is
-0.52 at trial 10 and p spans 0.65 to 0.69. The test replays those
trials with and without the prior.

**The mean log-slope prior's sd.** Without the prior, on a 2-D observer
with a 7 dB rise over a 100 dB axis, `mean_g` runs to its ceiling at
trial 5 and the log marginal likelihood to 0.00. With an sd of 1.5, two
LSE runs in five still run away (threshold error 3.3 dB on average). With
1.0 or 0.5 none does (0.9 and 1.1 dB under LSE, 1.5 and 0.8 under BALV,
five streams each), and 1.0 leaves the data more room to move the slope.

**The log-slope output-scale prior's center.** Threshold error in dB at
trial 150 (the worst replication in parentheses) and band MAE(p), for the
center at 1, 0.5 and 0.3:

```
                     1                  0.5                0.3
sensory 2   lse   3.10 (7.7) .244   1.87 (3.8) .198   1.83 (2.8) .189
            balv  2.05 (11.6) .174  2.81 (26.4) .186  1.11 (2.6) .152
sensory .5  lse   3.39 (3.6) .323   3.11 (3.9) .230   2.76 (3.4) .289
            balv  2.03 (2.7) .260   2.15 (3.0) .250   3.26 (5.6) .292
metabolic 2 lse   1.40 (2.1) .159   1.55 (2.9) .172   1.42 (2.0) .160
            balv  1.58 (3.1) .180   1.29 (1.9) .148   1.31 (2.1) .154
metabolic .5 lse  1.88 (3.1) .300   1.51 (1.8) .292   1.55 (1.8) .302
            balv  1.39 (1.7) .316   1.36 (1.7) .326   1.42 (2.0) .318
```

The threshold GP's lengthscale ends over 3 octaves in 0 to 5 runs of 20
on sensory at every center, and in 17 to 20 of 20 on metabolic. So 0.3
removes the sensory tail (worst replication 5.6 dB, against 11.6 at a
center of 1) and costs metabolic nothing outside its interval. It is also
better on the 2-D observer of the test (LSE 0.98 to 0.72 dB, BALV 1.07 to
0.75, 20 streams) and within noise on the 1-D observers. The cost is
sensory at beta 0.5 under BALV, 2.03 to 3.26 dB. 0.5 is worse than
either: its one bad replication is 26 dB. The lengthscale count shows
that a long threshold lengthscale is not the mechanism: it is the rule on
metabolic, whose threshold really is smooth, and rare on sensory at every
center.

**The fitted mean slope is low, and its prior stays.** `exp(mean_g)`
comes out at about half the true slope (0.24 to 0.30 per dB against 0.5
at beta 2), and the `mean_g` prior puts it there, not the Laplace
approximation. Measured on one metabolic beta 2 replication, with every
other hyperparameter at its fitted value: the Laplace log marginal
likelihood alone peaks at a slope of 0.51 per dB, the truth, and so does
the same marginal with the true Hessian in place of the Gauss-Newton one
(they differ by 0.1 nats at the peak and at most 1.1 on the shallow
side). The prior costs 1.9 nats between 0.24 and 0.51 per dB, which moves
the objective's maximum to 0.24, the fitted value, where the analytic
gradient is -2e-3. Tightening the mode to 1e-13 moves the fitted `mean_g`
by 4e-4.

A looser prior was measured, and it is the wrong fix. 20 replications on
each of metabolic and sensory at beta 2 and 0.5, trial 150, pooled over
the four cells. The slope ratio is `exp(mean_g)` over the true slope, the
band is MAE(p) where the true p is in [0.05, 0.95] on a 30 x 300 grid,
and each threshold is the mean error in dB (worst replication). The
center is the rise the prior expects, as a fraction of the intensity
axis; 1/4 is the default:

```
center  sd   slope ratio     LSE          BALV         EAVC      band
             lse balv eavc
1/4     1    .44 .54 .47   1.94 (3.6)   1.77 (5.9)   1.40 (4.3)   .22
1/4     1.5  .66 .79 .73   3.78 (10.3)  1.91 (6.4)   2.43 (7.3)   .23
1/4     2    .81 .92 .83   6.75 (9.7)   1.90 (5.4)   2.22 (8.2)   .23
1/10    1    .61 .70 .64   2.11 (7.0)   1.67 (3.9)   2.00 (6.5)   .23
1/10    1.5  .94 .86 .86   5.23 (10.3)  1.97 (4.5)   1.93 (5.1)   .23
1/10    2    .89 .88 .98   3.88 (11.4)  2.02 (6.1)   2.45 (6.3)   .23
1/20    1    .88 .82 .75   4.42 (11.0)  1.95 (4.6)   1.95 (5.4)   .23
1/20    1.5  .98 .90 .81   4.70 (13.6)  2.26 (4.8)   2.08 (5.9)   .24
1/20    2   1.01 .93 .97   5.82 (17.7)  1.71 (4.3)   2.60 (9.7)   .24
```

Every setting that lifts the slope ratio above 0.6 reopens the tail under
LSE, with worst replications of 7 to 18 dB. BALV does not care about the
prior, and the band error does not move at all. The 2-D observer of the
test agrees: at 1/4, sd 1 it gets 0.72, 0.75 and 0.60 dB under LSE, BALV
and EAVC with a band of 0.07 to 0.09, and every looser setting makes LSE
1.9 to 3.0 dB with a band of 0.14 to 0.20, while the slope under LSE and
EAVC overshoots the truth (0.5 to 1.0 per dB against 0.37). The mechanism
is the one the prior exists for: a level-set acquisition puts its trials
at the threshold, where the slope is poorly identified, and a fit with
room to steepen does so, into the flat tail where trials stop informing
the threshold. BALV, which spreads its trials, recovers the slope at any
setting (0.33 to 0.43 per dB on the 2-D observer against 0.37). The early
runaway stays rare everywhere: at most 5 runs of 20 have `mean_g` at its
ceiling or the log marginal above -2 by trial 25, and then only at 1/20
with sd 2.

Nor is the slope what holds the band error. A model with the exact slope
and a threshold off by the 1.1 to 1.3 dB this one is off by would score a
band MAE of 0.15 to 0.17 at beta 2, which is what it scores. At beta 0.5
an exact slope with a 1.4 dB threshold error would score 0.48, and this
model scores 0.26 to 0.31, because the posterior mean of p averages over
the threshold's uncertainty and is correctly shallower than any one
psychometric function. Per replication the band error tracks the
threshold error (correlation 0.46 to 0.93). At these widths the band is
a threshold-location metric, and the way to lower it is a better
threshold.

**The output-scale prior's center.** A same-data comparison with AEPsych
showed its model ahead early (field MAE(p) 0.144 against 0.233 at trial
25) and level late, and AEPsych puts a smoothed box on [1, 4] on the
output scale. Three priors ran on the same seeds: the log-normal centered
at 1 (the header's), the same centered at 3, and a smoothed box on
[1, 4] (flat inside, Gaussian tails of sd 0.05 in the logarithm). First
the metabolic phenotype at beta 2; each cell is field MAE(p), threshold
error in dB and the mean fitted output scale:

```
trial              25              50             100             150
LSE  center 1  .256 6.8 1.3  .163 3.7 2.1  .120 2.2 3.1  .077 2.0 6.4
     center 3  .165 8.6 3.8  .122 3.4 5.7  .078 2.3 9.8  .070 2.4 10.
     box 1-4   .177 5.7 4.0  .144 3.1 4.0  .111 1.9 4.0  .088 1.7 4.0
EAVC center 1  .222 7.4 1.6  .138 4.9 2.5  .081 2.6 4.4  .058 2.0 7.0
     center 3  .170 7.7 4.5  .109 4.1 6.5  .075 2.9 9.2  .065 2.6 10.
     box 1-4   .175 9.5 4.0  .121 4.3 4.0  .084 2.7 4.0  .069 2.0 4.0
```

Then the 1-D observer, 20 streams of 150 trials, field MAE(p), threshold
error and output scale:

```
trial                  25                  150
LSE  center 1   .120 .035 1.4    .058 .014 1.9
     center 3   .086 .040 3.7    .055 .016 4.2
     box 1-4    .087 .035 3.8    .043 .014 4.0
EAVC center 1   .117 .033 1.4    .069 .010 1.9
     center 3   .088 .028 3.6    .050 .013 4.1
     box 1-4    .086 .023 3.7    .049 .013 4.0
```

Early, the lead is real: at trial 25 either alternative cuts the field
error by about a third on both observers. Late, the three split. Centered
at 3, the prior lets the output scale run to its upper bound of 10 (39 of
40 audiometric runs end on it, against 1 of 40 centered at 1), and the
late threshold is the worst of the three: that is the runaway the prior
exists to stop. The box is not really a prior on these data: every fit on
both observers ends at 4.00 to 4.06, its upper edge, so it acts as an
output scale fixed at 4. Fixing it at 4 outright
(`desc.hyperparams.outputscale = 4`) gives the box's field errors to
within 0.01 at every trial count on the audiometric observer, but not its
late LSE threshold (2.00 against the box's 1.66 dB, both intervals about
+- 0.3), which says that this one number is seed noise. What the box
reliably does is trade a better early field (and a better late field on
the steep 1-D observer) for a worse late field on the audiometric one
(0.088 against 0.077 for LSE, 0.069 against 0.058 for EAVC), where the
data want an output scale of 6 to 7 by trial 150 and the box does not let
them. Late accuracy is the tie-breaker, and it splits between the two
observers, so it does not justify a change: the default stays centered at
1.

### The acquisition guards

**The level-set guard's thresholds** (5% of the candidates reclassified
after a fit that reclassified fewer than 2%) come from 1440 scheduled
fits (LSE, EAVC and BALV; metabolic and sensory at beta 2 and 0.5). After
the first two fits the median fit reclassifies under 2% of the
candidates. 9 fits worsened the threshold by more than 3 dB,
reclassifying 3 to 25%. The rule undoes 19 fits: 8 of those 9, none of
the fits that improved the threshold by more than 1 dB, and 113 dB of
added error in all. On the cross-method comparison's own seeds, an
independent check, it leaves every GP cell within its spread and takes
the metabolic beta 0.5 LSE cell to 1.89 dB (worst 3.74), against 4.09
(worst 37.8) without it. Neither a stronger prior nor a floor on the
lengthscale stops the jump itself: the mean prior holds the damage to
3.2 dB on the same trials, and a floor of one candidate spacing to 4.6.
The guard does not run for the psychometric model: extended to it as a
trial, it saw 4.8% of the candidates flip at the trial-125 fit of the
second psychometric-model tail in [Known tails](#known-tails), under its
5% trigger, so catching it would take retuning to one run.

**What the repeat guard does not do.** Instrumented, SEMIP with LSE
trips the repeat rule on every fourth trial for the whole session (145
trials, 35 fallbacks, and the flat test never fires), the acquisition
returns to the same candidate at once, and the candidate scores are
bit-identical between two runs with different seeds. So the guard is a
rate limiter there, worth 15 dB, and the run is still driven by the
design rather than by the observer: the fit puts the intercept output
scale at its ceiling, the latent variance swamps the responses, and the
level-set score becomes a function of the candidate set alone. 8 dB of
threshold error across 20 seeds takes only three distinct values for
that reason. A fallback that proposes the best candidate not yet visited,
instead of a Halton point, was measured and is not the answer: on one
phenotype at beta 2 it takes SEMIP with LSE from 13.9 to 9.8 dB, but
SEMIP with BALV from 2.7 to 5.3 dB and RBF with LSE from 1.7 to 2.3,
because a fallback that never repeats a candidate spends trials away
from the threshold in the runs that were working. The repair for the
SEMIP cell is in the model: `YAEP_MODEL_PSYCHOMETRIC`.

### Conjugate gradients in a fit

What a fit evaluation factors, measured with gprof on fold 0 of the 6-D
contrast sensitivity data (500 trials, the protocol of
`tests/compare/compare_gp_csfdata.py`: stepped fits until a whole one
moves the log marginal by less than 1e-3 nats):

- GP model: 189 evaluations for 40 gradients, 136 fit steps. Every
  evaluation is a warm-started Newton search, 3.4 steps on average, each
  a Cholesky of B (635 in all, 58% of the time). A gradient adds B^-1
  explicitly for the trace terms (27%). A third of the evaluations are
  not search at all: without `fit_pcg`, a rejected line-search point is
  undone by refitting the old point from the rejected point's mode, and
  the gradient step after an accepted point refits the point it is
  already at.
- Psychometric model: the Gauss-Newton mode search converges linearly,
  about 27 steps a search, each a Cholesky of I + U' K U: 16514
  factorizations for 552 searches (500 updates and 52 evaluations), 90%
  of the time.

Every solve can reuse a factor. The hyperparameters move a little per
line-search point and the Gauss-Newton U a little per step, so the factor
that the last evaluation or step left is a close preconditioner, and a
conjugate-gradient solve with it takes about 7 iterations of two matrix
products and two triangular solves (a quarter of a factorization at
N = 500, less below). The log determinant cannot be reused: the
objective is log p(y | f) - 1/2 a'h - log|B|, and a line search accepts
or rejects on it. On the same fits, 54% (GP) and 70% (psychometric) of
the accept-or-reject decisions were within 1e-3 nats, so an estimate of
log|B| (stochastic Lanczos, Hutchinson) would have to be good to well
under 1e-3 nats to leave them alone. That takes far more probe vectors
than a factorization costs (not measured), and it gives up
reproducibility. A factor reused for k evaluations gives no log|B| at the
new point at all. So every evaluation still ends in one factorization,
and `fit_pcg` removes the others.

An inexact Newton variant (solve only to 1e-3 of the last step's size)
cut the conjugate-gradient iterations by a third and was dropped: the
modes it left were less accurate, and so was the analytic gradient with
them. On ten audiogram sessions its psychometric fits stopped 0.38 nats
lower on average.

Thread CPU time on an idle x86-64 core, gcc -O2, fold 0, the shorter of
two runs. The fits reach the same point to the printed digits (136 and
779 steps both ways) and the same held-out log loss. The factorizations
fall from 635 to 101 (GP) and from 16514 to 555 (psychometric):

| | Column-walk B^-1 | Row-walk B^-1 (default) | Row-walk, `fit_pcg` |
|---|---|---|---|
| GP model, fit | 8.7 s | 6.9 s | 3.4 s |
| Psychometric model, updates | 32 s | 32 s | 14 s |
| Psychometric model, fit | 181 s | 168 s | 43 s |

The explicit B^-1 of the gradient walks rows: 44 ms at N = 500 against
118 ms for a column walk, with the same bits.

### Known tails

The cross-method comparison (`tests/compare/methods_compare.py`, streams
seeded [20170310, problem, replication]) has no collapsed run, and three
single replications that are poor for a reason the header does not fix:

- csf6 (6-D), GP model, LSE, replication 5: MAE(p) 0.125 and 82 contexts
  of 118 with no crossing at trial 300 (0.077 and 57 at trial 500). No
  hyperparameter is at a bound (contrast lengthscale 1.35 in 0.075 to 3,
  output scale 0.61, mean 0.05). The cause is the problem's numbers: with
  guess 0.5 and no lapse, p at the prior mean is 0.75, the target, so in
  every context that the data have not reached, the column crosses or not
  on the sign of a mean near 0, and LSE in 6-D leaves most contexts
  unreached. Replication 4 of the same method has 25.
- The psychometric model with LSE: metabolic+sensory beta 2 replication
  14 (9.5 dB) and older-normal beta 0.5 replication 10 (7.6 dB). The
  log-slope output scale is not at its ceiling (0.33 and 0.49 of 10). In
  both, a fit shortens the threshold GP's frequency lengthscale (3.2 to
  0.55 at trial 65; 9.1 to 1.35 at trial 125, after the model sat at
  1.15 dB for 40 trials), which is the GP model's short-lengthscale jump,
  and LSE then puts 59 and 49 of its 150 trials in one frequency column.
  EAVC on the same streams ends at 0.85 and 0.93 dB.
- The 2-D CSF, GP model, EAVC, replication 12: 7.0 dB. The error is all
  in the highest-frequency columns, whose threshold (-5 dB) is at the top
  of the box: the posterior mean falls and rises again along intensity
  there, and the first crossing is at -42 dB. `desc.monotone_dims` on the
  intensity removes it (1.9 dB); see
  [Monotonic projection](#monotonic-projection).

## Frame budget

The number that matters to experiment code is not flops per trial but
whether the two calls between trials fit in the 16 ms a 60 Hz display gives
between one frame and the next. When they do, the trial loop is a straight
line. When they do not, the caller has to move the work to a thread, pace
it across frames, or accept a variable inter-trial interval, and each of
those is a source of bugs the header cannot see. So every bench prints its
times against the 16 ms line, the manuals say which configurations fit on
the bench machine, and where a configuration does not fit the header
offers a knob rather than a shrug. The measured column quotes the header
manuals: ysp/quest.h 0.5.2 and ysp/aep.h 0.14.0 on one i7-1360P laptop core
under WSL2, gcc -O2.

| Header | What costs | Measured `next` + `update` | Knobs that bring it under the line |
|---|---|---|---|
| ysp/stair.h | nothing; O(1) per call | 1 to 4 us through the Python binding ([adapt_comparison.md](adapt_comparison.md)) | none needed |
| ysp/quest.h | one pass over the S x P x K table per `next` | Psi-marginal 0.91 ms; with `no_table` 17.9 ms, which does not fit | `subset_size` (Watson's random subset, divides the pass), a coarser grid, `no_table` is the slow direction, the async layer |
| ysp/aep.h | a Cholesky per Newton step per `update` (N^3 / 3), M N^2 per `next`, and the hyperparameter fit (10 to 40 refits) | M = 256 in 2-D: fits to N = 347 with LSE and N = 285 with EAVC, both with an exact refit every trial; past 400 with no refit inside the loop | `refit_every` (rank-one update between full refits), fewer candidates, `yaep_fit_step` (one gradient step per interval), `fit_every`, the async layer |

The QUEST+ path is memory-bound once the per-cell logarithm is gone (the
entropy decomposition in the header's LAYOUT section) and the loops are
contiguous dot products; the memory floor is set by the table size, which
is a design choice. The GP path is compute-bound and grows with the trial
count, so the manual states the largest N that fits for the configurations
its bench runs, measured, and the caller picks a `max_trials` or a
`refit_every` from that. The GP hyperparameter fit never fits: it is
resumable one step at a time (`yaep_fit_step`) so it can be spread across
intervals, or run in a block break.

None of this is a timing claim about a rig. The benches measure one
machine; the manuals report what they measured; a rig runs the bench
before it trusts the number.

## Inference on a thread

Cutting the runtime has a floor: a QUEST+ selection is bound by the table's
bytes, and a GP refit grows with the trial count, so a 400-trial session or
a hyperparameter fit will never fit a frame. The other half of the answer
is to not do the work on the frame loop's thread at all: submit the
response, let a background thread run `update`, `next` and any fitting,
and read the proposal out when the inter-trial interval ends. That turns
the frame budget from a hard constraint into a contract the code can check
("is the next stimulus ready?"), and it makes background fitting free: the
thread runs `yaep_fit_step` whenever nothing is queued.

Three pieces, in order of dependency:

- **`yrt_pump` in ysp/rt.h.** A worker thread with a fixed-size message
  ring (caller-provided or inline; no heap), an `on_msg` callback the
  thread calls for each message in order, an `on_idle` callback it calls
  repeatedly while the ring is empty and the callback says there is more
  to do, a lock the caller takes to read what the callbacks published, a
  sequence number per submit and a "done through seq" the caller polls or
  waits on with a timeout. It runs at normal or below-normal priority and
  never climbs the scheduling ladder, so it cannot steal from the frame
  loop or from a deadline worker. Stop drains the ring by default, because
  a submitted response must not be lost; an option drops instead. This is
  the generic piece, and the only one with OS code.
- **`yqst_async` and `yaep_async`.** Thin layers, compiled only under
  `YQST_ASYNC` / `YAEP_ASYNC`, which is when those headers include
  ysp/rt.h. `submit(x, outcome)` returns at once; `poll(&x)` returns the
  seq of the proposal that accounts for every submitted update, or 0 while
  one is being computed; `wait(timeout, &x)` is the blocking form for the
  interval; a snapshot struct (proposal, done flag, a threshold at a
  configured context, the posterior mode) is published under the pump's
  lock after every message, so the cheap estimates never race. Anything
  richer stops the pump, which hands the handle back to the caller.
  `on_idle` runs one fit step for the GP header.
- **The bindings** use the async layers, because a Python trial loop is
  exactly the place where a blocking 30 ms call between frames hurts and
  a background C thread costs nothing (it never touches the interpreter).

What it does not do: it does not make a slow configuration fast, it only
moves it; the runtime work above still decides how many trials a session
can afford. And it does not queue past the ring: a caller that submits
faster than the thread drains gets `YRT_ERR_FULL` and keeps its
response, which is the honest failure.

## Sizes and costs

Stated in the headers per configuration; summarized here for the choice
between them.

| Header | Handle | Heap at open | Per `next` | Per `update` |
|---|---|---|---|---|
| ysp/stair.h | 28 KB (28168 bytes; 1024 trials inline) | none | O(1) | O(1) |
| ysp/quest.h | 97 KB (99624 bytes; 2048-trial history inline) | S P K floats, plus S P floats of per-cell outcome entropy on the joint path, plus a few P doubles; Psi-marginal 4.5 MB, qCSF 173 MB or `no_table` | S P (K+1) multiply-adds and S K logs (joint), S P K and S K n_marg logs (marginal); memory-bound at 0.6 to 0.8 ns per cell measured | P K |
| ysp/aep.h | 2.9 KB (2904 bytes); the history is in the heap block, 144 bytes a trial | (1 + K) N^2 doubles, M^2 for a look-ahead acquisition, vectors, the history; N = M = 512 Bernoulli is 6.5 MB with LSE and 10.5 MB with EAVC | M N^2, plus M^2 N and M^2 for a look-ahead | 2 to 4 Cholesky (N^3 / 3 each), K times that under categorical, O(N^2) under Gaussian or past `pcg_threshold`; a hyperparameter fit is up to 40 refits |

The handle sizes are `sizeof` on x86-64 at the default ceilings, and the
heap sizes are what `yqst_memory_size` and `yaep_memory_size` return. The
operation counts are counts, not times. `examples/quest/bench.c` and
`examples/aep/bench.c` time a desc and print the numbers to log.

## Verification

The results are below, and the ysp/aep.h benchmark tables are in
[Measurements behind the ysp/aep.h defaults](#measurements-behind-the-yspaeph-defaults).
The comparison scripts are in `tests/compare/`. They are
not CI, because AEPsych pulls PyTorch, PsychoPy is a heavy install, and
MATLAB needs a license, but they are the acceptance tests.

### Results

- **All three headers.** Compile checks as C99, C11 and C++17 under
  `-Wall -Wextra -Wpedantic -Wshadow -Werror`, and under MSVC `/W4 /WX` in
  its default C dialect and as C++17. The CMake registry has each header with
  `YSP_THREADS_<name> OFF` and all three platforms in
  `YSP_PLATFORMS_<name>`, and the interface target links `m` on Linux for
  `libm`. `ysp/quest.h` and `ysp/aep.h` also build and run their test with
  the async layer on (`YSP_ASYNC_<name>`), clean under ThreadSanitizer.
- **ysp/stair.h.** `tests/adapt/stair_test.c` checks hand-derived
  tracks for four rules, every step type, the limits and the stop reasons.
  A simulated Weibull observer over 204000 pooled trials puts the
  empirical proportion correct within 0.007 of `yst_convergence_p` for
  1-up-2-down, 1-up-3-down and a weighted 1-up-1-down.
  `compare_stair_psychopy.py` replays fixed response sequences through
  `ysp.stair` and PsychoPy's `StairHandler` (1-up-2-down and 1-up-3-down
  and 2-up-1-down, step schedules, the initial rule on and off, limits,
  linear, dB and log steps): no proposal differs on any trial, the
  reversal indices and levels are the same, and the estimates agree, the
  log and dB cases to 1e-15 because PsychoPy multiplies where the header
  adds in log units. `compare_stair_palamedes.m` replays `PAL_AMUD` through
  the MEX binding in MATLAB R2023a: eight configurations are identical
  trial for trial. The two differences are Palamedes' design choices (it
  keeps the opposite-direction counter when a response causes no step; a
  caller-changed step after the reversing update applies one trial later
  than a schedule does), and ysp/stair.h states both.
- **ysp/quest.h.** `tests/adapt/quest_test.c` makes 14770 checks
  against an independent double-precision reference (15121 with the async
  layer). `compare_quest_questplus.py` runs `ysp.quest` and questplus
  2023.1 on Psi and Psi-marginal grids with one response stream: 180 of
  180 selections identical, no ties, largest posterior difference 6.8e-8,
  which is the float table. The marginalized selection, which questplus
  lacks, was checked against the marginal entropy computed in NumPy from
  questplus's own table. `methods_compare.py --replay QuestPlus.nb`
  replays all 17 runs saved in Watson's own Mathematica notebook, the
  reference implementation behind the QUEST+ paper, through `ysp.quest`:
  1504 trials, 1452 identical selections, 52 ties within 2e-8 bits (38 of
  them exact symmetries of the circular example), 0 differences, and all
  17 final joint modes identical, across every example in the paper
  (threshold; threshold and slope; threshold, slope and lapse; cumulative
  normal; spatial and spatiotemporal CSF; Thurstone scaling; blur; rating
  with 3 and 4 categories; circular categorization). mQUESTPlus itself
  runs in MATLAB through the MEX binding (`compare_quest_mquestplus.m`):
  mQUESTPlus drives each run, both are updated with its stimulus, and on
  the paper's figure 2, 3 and 4 examples plus a marginalized case, 0 of
  424 selections differ (32 ties within 7e-10 bits, resolved by the
  header's tie rule) and the posteriors agree to 4.3e-7. Palamedes'
  `PAL_AMPM` (Psi and Psi-marginal) gives identical selections over 60
  trials each, with posteriors within 5.7e-8.
- **ysp/aep.h, the AEPsych audiometric benchmark in C.** Owen et al. 2021
  benchmark on four audiometric phenotypes (Dubno et al. 2013, thresholds
  at eight frequencies, cubic-spline interpolated, probit latent
  `(x - theta(f)) / beta` over 0.125 to 16 kHz by -20 to 120 dB HL), 5
  Sobol plus 145 adaptive trials, and two metrics: mean absolute error of
  the probability field over a 30 x 30 grid, and of the 0.75 threshold by
  local linear interpolation along the intensity axis.
  `examples/aep/audiometric.c` runs that protocol on `ysp/aep.h` (every
  acquisition, both kernels, and the psychometric model) and on
  interleaved `ysp/stair.h` staircases as the classical baseline the paper
  left out, at 20 replications, and writes the per-trial curves to a CSV.
  The paper reports curves, not numbers, so the C run is compared by eye
  with its Figure 7 and its qualitative findings (LSE best for threshold,
  BALV for the surface), which it reproduces.
  [The audiometric benchmark](#the-audiometric-benchmark) has the tables.
- **ysp/aep.h beside AEPsych, in one process.** `compare_gp_aepsych.py`
  runs `ysp.aep` and AEPsych 0.8.0 (variational GP classifier, its own LSE,
  EAVC and BALV acquisitions optimized continuously) on the metabolic
  phenotype at beta 2, 10 replications, the same Sobol init points and
  the same response stream. Threshold error at 150 trials, dB: EAVC 2.09
  against 2.23 (within the replication error), BALV 4.45 against 7.10
  (better), LSE 2.06 against 1.29 (worse, intervals barely overlapping).
  Field error, MAE(p): about half of AEPsych's for every method at 100 and
  150 trials, and AEPsych's plateaus with a narrow interval, which looks
  like a systematic bias of its model on a field whose probit rise spans a
  small fraction of the axis; not verified. Cost per trial: 6 to 13 ms
  against 4 to 8 s, with AEPsych refitting every trial and both sides
  sharing a loaded machine, so the ratio is an order of magnitude, not a
  number. The LSE gap was the candidate grid: with 11 x 21 candidates the
  intensity spacing is 7 dB, and on the same replications a 31 x 61 grid
  reaches 1.14 +- 0.18 dB against AEPsych's 1.29 +- 0.17, at 13 ms per
  trial, while fitting the hyperparameters every trial instead of every
  20 changes nothing and costs ten times more. So the candidate count is a
  cost knob with an accuracy price for the myopic acquisition. The
  header's answer to the grid cost is `refine_steps`, a coordinate-wise
  golden-section refinement of the acquisition between the grid winner's
  neighbors: two rounds take LSE from 2.06 to 1.44 +- 0.16 dB and EAVC
  from 2.09 to 1.44 +- 0.28 on the same replications, inside AEPsych's LSE
  interval and better than its EAVC, for no measurable time, at the price
  of a field error that rises from 0.06 to 0.08 because trials sit closer
  to the level set. The default stays 0 so every earlier number
  reproduces. Through the binding the psychometric model with EAVC reaches
  1.26 +- 0.09 dB and a field error of 0.012, against AEPsych's best of
  1.29 dB and 0.18.
- **ysp/aep.h and AEPsych on the same data.** A same-data run (both models
  fit from scratch to identical trial sequences, Sobol and adaptive, 10
  replications) isolates the model from the acquisition. In the
  transition band (true p in 0.05 to 0.95) the two agree and are equally
  too shallow, since a stationary RBF with a 30 to 40 dB lengthscale
  cannot represent a 7 dB rise. Outside it AEPsych's error is 1.25 to 2
  times this header's (0.163 against 0.082 at 150 adaptive trials), the
  models' p fields differ by 0.03 to 0.08, and their threshold curves by
  1.2 to 2.8 dB, with this header's nearer the truth. The lengthscales and
  means the two fit are close. The one systematic difference is the output
  scale, which AEPsych's default model fixes at 1 (no ScaleKernel) while
  this header fits 4.5 to 6.3, and a latent with prior sd 1 on a 140 dB box
  cannot reach p = 0 or 1 far from the threshold. Rerun with AEPsych's
  amplitude fitted (a ScaleKernel under its box prior on [1, 4]), the two
  models agree on identical adaptive data: fields differ by 0.016,
  threshold curves by 0.14 dB, both at 1.43 dB error. So Laplace with a
  candidate set and variational with an optimizer give the same estimate;
  what differed was a kernel default. The one place AEPsych's freed model
  is better is early (0.14 against 0.23 field error at 25 trials), because
  this header's output-scale prior is centered at 1 and climbs slowly.
  Remeasured on both observers with the center at 3 and with AEPsych's box
  on [1, 4]: either alternative cuts the early field error by a third, but
  a center of 3 lets the scale run to its ceiling in 39 of 40 runs and
  gives the worst late threshold, and the box is a fixed scale of 4 in all
  but name (every fit ends on its edge), which wins late on the steep 1-D
  observer and loses late on the audiogram, where the data want 6 to 7.
  The default stays centered at 1, and the manual tells a session that
  cares about its early estimate to fix the output scale at 4.
- **On real human data the models do not differ.** `compare_gp_csfdata.py`
  cross-validates on Letham et al. 2022's CSF dataset (1001 trials from
  one observer over six stimulus dimensions; downloaded at run time, not
  vendored): held-out log loss 0.529 for AEPsych in every variant, 0.537
  to 0.541 for the GP and psychometric models here, 0.543 for logistic
  regression on the raw inputs, all inside fold noise. Contrast and
  pedestal carry the signal, every model puts temporal frequency and
  eccentricity at long lengthscales, and the field is close to linear at
  this trial count, so any smooth model does the same and the acquisition
  is where methods differ. The model gaps measured on the synthetic
  audiogram come from its curvature. The run found two things in the
  header. The fit's 40-evaluation budget does not converge on this data;
  it is now a runtime knob with a convergence report (v0.13.0). And the
  psychometric model's converged fit cost 541 s against 33 s for the GP
  model at 500 trials in 6-D, on a loaded machine; `desc.fit_pcg`
  (v0.14.0, opt-in) takes the fits to 43 s and 3.4 s on an idle core.
  The same dataset as Letham et al.'s 6-D level-set problem (a GP fit to
  the trials as the truth, target 0.75, 10 Sobol plus 290 trials, 10
  replications) is in [adapt_comparison.md](adapt_comparison.md): the
  psychometric model beats the GP model on field error under every
  acquisition, BALD best; no method resolves the threshold to 0.1 log10
  contrast in 300 trials, and the two candidate truth surfaces (AEPsych's
  fit and this header's, equal in likelihood on the data) disagree by 0.22
  log10 units on that same threshold, so at this trial count the threshold
  metric cannot separate methods and the field error can. The run also
  found the GP model fitting itself into a flat p = 0.5 state under a 0.5
  guess floor. The prior on the GP model's mean (v0.5.0) fixed that, and
  the test replays the case.
- **The methods against each other.** [adapt_comparison.md](adapt_comparison.md)
  runs the three headers on Watson's examples, the AEPsych paper's test
  functions and the csf6 problem, and says which method to use when.

### Open items

- **Laplace band coverage.** The coverage of the `[lo, hi]` band from
  `yaep_threshold` at 95% nominal is not measured.
- **Categorical acquisitions.** The one-against-the-rest scores under
  `YAEP_LIK_CATEGORICAL` have no Monte Carlo check through `desc.rng`.
- **Ordinal likelihood.** No comparison with AEPsych's `OrdinalLikelihood`
  on a simulated rating observer.
- **Psychtoolbox QUEST.** `QuestDemo` and the `YQST_SELECT_QUANTILE`
  placement are not compared; Psychtoolbox is the one QUEST reference
  implementation not run.
- **Platforms.** Nothing has run on a platform other than x86-64, or in a
  browser.
- **A second translation unit.** Each compile check is one translation
  unit with the implementation. No check includes a header a second time
  without it, in the same program.

## Open and close, messages and signed timeouts (stair v0.2.0, quest v0.6.0, aep v0.15.0)

These versions apply the repository conventions (README.md, Conventions)
to the three headers. No number changed: the posterior, the proposals and
the snapshots are bit for bit the previous versions'.

- **One lifecycle.** The async layers make a thread from a desc, so they
  open and close: `yqst_async_open()`, `yaep_async_close()`. A snapshot
  restore fills a handle and allocates, so it is an open too:
  `yqst_open_saved()` and `yaep_open_saved()`. `yst_close()` is new and
  releases nothing, so that every open has a close.
- **Messages from the calls that change the handle.** Before, only open
  wrote the message. Now a failed next, update or fit writes it too, so a
  log line can say why the trial loop stopped. The work moved into private
  bodies and the public call adds the message, so the success path gains
  one branch and no `snprintf`. The const queries (predictions,
  estimates, grids) still return a code or NaN and write nothing: a reader
  that holds a const pointer never writes the handle. `yaep_next()` and
  `yaep_argmax()` return -1 for a point that is not a candidate, so only a
  code below -1 writes a message.
- **Signed timeouts.** `yqst_async_wait()` and `yaep_async_wait()` take an
  `int64_t` timeout in nanoseconds, the type of `yrt_pump_wait()`. The
  Python and MATLAB bindings keep `timeout_s` in seconds and convert; their
  "wait forever" is `INT64_MAX` now.
- **`yqst_prior_normal()` returns an int.** False meant only "bad
  arguments", so it is 0 or `YQST_ERR_ARG` like every other call that can
  fail.
- **USAGE builds as C99 and C++17.** The examples zero the desc and set
  fields. Designated initializers are C++20, and MSVC rejects them in
  C++17 (C7555).

Checked on 2026-10-10 (Windows 11, MSVC 19.44 /W4 /WX as C and C++17, with
and without the async layers, and MinGW-w64 gcc -Werror): the three tests
pass with new checks for the messages and for close on a zeroed handle,
after a failed open and twice. The compile checks name the open, close and
wait calls by type.

## Parameter tables and the staircase snapshot (stair v0.3.0, quest v0.7.0, aep v0.16.0)

These versions close two gaps of the experiment definition
([experiment_format.md](experiment_format.md), 1.4): G6, a parameter table
for each method's desc, and G12, a snapshot for ysp/stair.h. No number
changed in any of the three headers.

### One table shape for the three headers

`yst_params()`, `yqst_params()` and `yaep_params()` return a static array of
rows with the fields of the existing tables (`name`, `type`, `min`, `max`,
`def`, `unit`, `doc`) and one more, `values`, which an enum fills with
`"name=value"` pairs in value order. The loader reads the key set and the
enum names from the table, and the designer builds its panels from it, so
the two cannot drift apart (rig_spec principle 8). The new tables of the
other headers have the same shape, so a loader reads every table one way.

Decisions:

- **A row per field a definition sets, not per field of the struct.** The
  pointers that a definition cannot hold are not rows: the custom model and
  its context, the generator and its context, and the caller's memory. A
  row's doc says when a value needs one of them (`pf` custom, `tiebreak`
  random, `subset_size`, `acq` thompson).
- **Arrays get a row that says so.** An axis's points, a prior, a
  per-dimension bound and a candidate list do not fit one scalar. Their type
  ends in `[]` (`"f64[]"`, `"i32[]"`, `"enum[]"`) and the doc names the
  length (n, n_dims, n_outcomes - 1, P). Array-of-struct members are named
  with `[]` (`stim[].lo`), struct members with a dot (`hyperparams_min.mean`,
  `priors.mean_g.ceiling`). `dim_kind` is an `"enum[]"` with `values`; the
  shared shape says `values` is for `"enum"`, and an array of enums needs
  the same names.
- **`def` is what a zero means when every other field is at its default.**
  ysp/aep.h has zeros whose meaning depends on other fields (a lengthscale
  is a quarter of its dimension's range; the psychometric model derives its
  scales from the intensity axis). Those rows have `def` 0 and the rule in
  the doc after "0 = ", and a doc that names an exception
  ("(psychometric: ...)") marks the context where `def` does not hold. A
  required field has `def` 0, which can be outside `[min, max]`, and its doc
  starts with "required".
- **The ranges are what open() accepts on its own.** A bound that another
  field sets (`select_param` below `n_param`) gives the widest range and the
  doc the rest.

The tests check each table against a list of the desc's fields that the
test writes by `offsetof`, so a row must name a real field of the right
type, and every field must have exactly one row. Each enum's values must
equal the text the test writes from the C enum, and one past the last value
must make open() fail. Each scalar row is zeroed in a desc that opens. If
open() refuses the zero, the row must say "required". If it opens, the
zero must read back as `def` (stair and quest keep the resolved desc), and
the zero and `def` must run the same session. For ysp/aep.h, which resolves
its defaults where it uses them, "the same session" is 10 trials compared
by their snapshot state bytes, the resolved priors and the fit's bounds. The
comparison runs in six contexts (the default, UCB, GAUSSIAN, ORDINAL, the
semiparametric kernel, the psychometric model), each with the fit off and
on: 363 comparisons over the 83 rows.

### The staircase snapshot

`yst_save_size()`, `yst_save()` and `yst_open_saved()` have the form and
the rules of `yqst_save()`: magic `"YSTR"` and a format number, every
integer little-endian byte by byte, the desc as open() resolved it compared
by the same writer that writes it (so a mismatch names its field), range
checks on every number read, and a failed load that leaves the handle
closed with the reason in `yst_error()`.

The snapshot holds the state (counters, the rule's level, the history, the
recorded reversals), not only the history to replay. A replay is the same
on one build, but a LOG or DB staircase computes `log10()` and `pow()`,
and two C libraries can differ in the last bit. The state moves between
platforms as it is; a replay on another platform could resume one ulp away
from the saved session.

The header's capacities are not in the format. A snapshot with more trials
than this build's `YST_MAX_TRIALS` is refused with a message that names the
macro. The format writes the number of reversals it recorded, so a
snapshot from a build with another `YST_MAX_REVERSALS` is refused instead
of read past the arrays.

Size: 143 bytes with a one-step schedule, 8 more for each further step, 20
a trial and 12 a recorded reversal (2,383 bytes after 100 trials with 20
reversals). The test checks the formula.

### The fuzz target and what it found

`tests/fuzz/adapt_fuzz.c` feeds untrusted bytes to all three readers:
`yst_open_saved()`, and the existing `yqst_open_saved()` and
`yaep_open_saved()`, which had no fuzz target. Its first 60 seconds found a
read outside an array in ysp/aep.h: the reader took any finite recorded
outcome, and the next ORDINAL update indexed the cutpoints with it. v0.16.0
refuses an outcome that is not an integer in 0..K-1 (a non-finite one under
GAUSSIAN). A staircase that loads must save back to exactly the bytes it
read, and the target aborts if not.

After the fix, 747,740 inputs over 27 minutes (libFuzzer with ASan, MSVC
19.44, Windows 11, about 480 inputs a second from 28 seeds: real snapshots
of seven descs cut at four points) found nothing more. The 1,304-input
corpus replays clean under gcc 11.4 with `-fsanitize=address,undefined`
(WSL2).

## Renamed: hyper is hyperparams (aep v0.17.0)

The Windows SDK's rpcndr.h, which `<windows.h>` includes, has `#define
hyper __int64`. ysp/aep.h 0.16.0 had fields of that name (`desc.hyper`, the
handle's and the snapshot's `hyper`), so a file that included `<windows.h>`
before ysp/aep.h did not compile. The player's `player/impl.c` failed this
way on MSVC: ysp/gfx.h's implementation brings the SDK headers in before
ysp/aep.h. Two tests had worked around it with `#undef hyper`; a user's
file had no such fix.

The user's decision (2026-11-11): rename everywhere, so that C, the
experiment format, the bindings and the documents use one name. Old AEP
definitions and scripts that use `hyper` break.

| Was | Is |
|---|---|
| `yaep_hyper` | `yaep_hyperparams` |
| `hyper`, `hyper_min`, `hyper_max` (fields, Python keywords, MEX fields) | `hyperparams`, `hyperparams_min`, `hyperparams_max` |
| `"hyper.outputscale"` (parameter table, definition key) | `"hyperparams.outputscale"` |
| `GP.hyper()` (Python), `Snapshot.hyper` | `GP.hyperparams()`, `Snapshot.hyperparams` |

Names that do not collide with a macro stay: `yaep_get_hyper()`,
`no_hyper_prior`, the MEX command `get_hyper`, Python's `Hyper`.

What did not change: the layout of every struct, the snapshot format, and
every number. Measured on the Linux desktop (gcc 12.2, Release), 0.16.0
against 0.17.0: the output of `test_aep`, `test_aep_async`, `aep_sim`,
`aep_audiometric`, `aep_optimize` and `aep_pairwise` is the same except
the version line and the timing columns; `aep_async` differs in its
thresholds, and so do two runs of the same 0.16.0 binary, because its fit
runs in the gaps between frames. `tests/compare/compare_gp_aepsych.py
--libs ysp --reps 3` gives the same 271 CSV rows except `ms_per_trial`.
The parameter-table check still makes 363 comparisons over 83 rows. A
rename by text alone would have made it 307: the test picked the fixed
fields by `strncmp(name, "hyper.", 6)`, and with the new name 6 bytes
also match the bound rows.

`tests/compile/windows_macros.c` now compiles every header after the
macros of `<windows.h>`, so a name of this kind fails CI on Linux (see
that file for the list and its source).

## Bindings

In the shape of the transport bindings: one distribution per header under
`bindings/python/` on the Limited API, sharing the `ysp` namespace
(`ysp.stair`, `ysp.quest`, `ysp.aep`), and one MEX function per header
under `bindings/mex/` (`ysp_stair`, `ysp_quest`, `ysp_aep`). No NumPy
dependency: axes and candidate sets come in as sequences or buffers, and
the posterior and the history come out as buffers NumPy can read. The
`rng` callback is a Python callable, or in MATLAB a function handle or an
integer seed for a splitmix64 generator the module keeps. A custom
psychometric function in `ysp.quest` is a vectorized callable passed as
`pf_batch`, which the header calls once per stimulus instead of once per
cell (see
[Custom models](#custom-models-a-batch-callback-in-quest-none-in-the-gp-header)).
`Async` in `ysp.quest` and `ysp.aep`, and `async_*` in the MEX functions,
wrap the headers' async layers.

### Enums in the aep bindings

`ysp-aep` 0.17.0.1 and the MEX `ysp_aep` 2.0.0 (2026-12-14) follow
[One way: enums](bindings.md#one-way-enums). One table in
[ysp_aep_bind.h](../bindings/python/ysp_aep/ysp_aep_bind.h) gives the
names to both bindings.

- Python: each set is an `IntEnum` of `ysp.aep`: `Lik`, `Kernel`, `Link`,
  `Model`, `DimKind`, `Acq` for the desc, and `Stop` and `ErrorCode` for
  the results (`stop_reason`, `Error.code`, a snapshot's `stop`,
  `update_rc` and `threshold_rc`). A keyword takes a member of its class
  only (`dim_kind` a list of `DimKind`); a name, a bare int or `None`
  gives `TypeError`. `Async.policy` is a `ysp.rt.Policy`: `ysp.rt` owns
  the set of `ysp/rt.h`, `ysp-aep` depends on `ysp-rt` and does not
  re-export the class. The module ships `ysp-stubs/aep.pyi`.
- MEX: a desc's `lik`, `kernel`, `link`, `model`, `acq` and `dim_kind`
  are lower-case names, in any case; a number gives `ysp_aep:arg`. A
  result is the name: `stop_reason`, an update's code, a snapshot's
  `stop`, `update_rc` and `threshold_rc`, and `async_policy`. The error
  ids are the code names (`ysp_aep:nocross`); `'strerror'` is gone. No
  set is in a numeric array (a snapshot's `proposed` is an index or a
  code), so there is no `'constants'`.

### Enums in the stair and quest bindings

`ysp-stair` 0.3.0.2, `ysp-quest` 0.7.0.2 and the MEX `ysp_stair` and
`ysp_quest` 2.0.0 (2026-12-14) follow the same rules. The tables are
[ysp_stair_bind.h](../bindings/python/ysp_stair/ysp_stair_bind.h) and
[ysp_quest_bind.h](../bindings/python/ysp_quest/ysp_quest_bind.h).

- `ysp.stair`: `Rule`, `StepType` and `Estimator` for the arguments,
  `Stop` for `stop_reason`, and `Event`, an `IntFlag`, for what `update`
  returns. There is no error-code class and no `strerror`: no call returns
  a code, and each failure raises its own exception. The MEX `update`
  returns a cell of event names (`{'step', 'reversal'}`), and
  `'strerror'` is gone there too.
- `ysp.quest`: `PF`, `Select`, `Tiebreak` and `Estimator` for the
  arguments, `Stop` for `stop_reason` and a snapshot's `stop`, and
  `ErrorCode` for a snapshot's `update_rc` and for `strerror`. The code is
  a class here because a snapshot carries one: the async thread cannot
  raise into the caller. `Async.policy` is a `ysp.rt.Policy`, as in
  `ysp.aep`; `ysp-quest` depends on `ysp-rt`. In MATLAB the same values
  are lower-case names, and `'strerror'` takes a name.
- Both: an argument takes a member of its class only (in MATLAB a name, in
  any case); a string, a bare int or `None` gives `TypeError` (in MATLAB a
  number gives `ysp_<name>:arg`). The `MAX_*` sizes and `ASYNC_QUEUE` stay
  int constants. The stair, quest and aep sets have the same class names
  in places (`Stop`, `Estimator`) but different members and values, so
  each module owns its own; only `Policy` is shared.

The point is comparison. Each binding came with the comparison script that
runs it beside its reference implementation on one response stream; see
[Verification](#verification).

## Open questions

- Whether the categorical one-vs-rest acquisition is good enough, or the
  Monte Carlo score should be the default when `desc.rng` is present. Not
  measured; see [Open items](#open-items).
- Ordinal cutpoint fitting with few trials per category is poorly
  conditioned. The header defaults to fitting them when `desc.fit` is on.
  Whether that default should flip to fixed is not measured.

Answered since: the GP trial ceiling. Conjugate-gradient Newton steps
(`desc.pcg_threshold`) lift the Laplace refactorization. The history now
lives in the memory block, so `YAEP_MAX_TRIALS` can be raised to 2048
without growing the handle, and the N^2 matrices are the caller's memory
(97.9 MB for Bernoulli at N = 2048, M = 256). A single-precision build
(`YAEP_REAL=float`) halves the matrices and passes the same test with
the tolerances its PRECISION section lists, but it saves memory, not time,
so double stays the default.

## WebAssembly

The four computation headers compile under emcc with no change and their
full test suites pass under node with the same numbers as native
(checked in the `emscripten/emsdk` image; CI runs the same). Two facts
for a browser rig: the handles are large and the tests keep them on the
stack, so the build needs a real stack (`-sSTACK_SIZE`) and memory growth
for the arenas; and ysp/rt.h 0.4.0 has an Emscripten branch (clock via
`clock_gettime`, the scheduling ladder collapsed to normal, waits as
nanosleep plus spin for worker threads, node and tools, never the browser
main thread, threads under `-pthread` with cross-origin isolation), so
the pump and both async layers run under node: the QUEST+ and GP async
suites pass there bit-identical to their synchronous runs. Nothing has
run in a browser yet; the main-thread and clock-coarsening statements
are the browsers' documented rules. The synchronous calls fit a
`requestAnimationFrame` interval as they fit a display frame, so a
browser experiment needs neither threads nor the pump. ysp/serial.h has
no wasm backend; a Web Serial transport would be a new backend.

## What AEPsych covers, and what this collection did about it

Compared against AEPsych's current model, acquisition and generator lists
(2026-09-23). Every item below is implemented, by ysp/aep.h 0.14.0 at
the latest, with its own tests, benchmark numbers in the header's manual,
and a version bump; none changed a measured default, so every earlier
number still reproduces.

1. Runtime prior knobs. Every prior parameter is in a `priors` block in
   the GP desc with zero as the measured default, so a binding can set it
   per session; `no_hyper_prior` stays as the master switch.
2. Optimization acquisitions on the GP: UCB, expected improvement and
   Thompson sampling, with `yaep_argmax`, for "find the setting the
   observer prefers" rather than a level set.
3. Pairwise comparisons: a pairwise probit likelihood (two points per
   trial, which was preferred), Laplace on the difference, a latent
   utility with its argmax.
4. Mixed parameters: integer and categorical dimensions with a categorical
   kernel, honored by candidates, init, refinement and the threshold search.
5. Monotonic projection of the posterior mean in chosen dimensions.
6. Scale: conjugate-gradient Newton steps with the previous factor as
   preconditioner (`pcg_threshold`, default 512, so earlier results are
   untouched). Measured update cost at N = 512, 1024 and 2048: 15, 130 and
   1170 ms against 34, 340 and 3860 ms factored; the crossover is near
   N = 100. Past about 400 trials no exact update fits a frame either
   way, and the manual points long sessions to the async layer or
   `refit_every`. Fits and the psychometric model's mode search got the
   same treatment in v0.14.0 behind `fit_pcg`, off by default: one
   factorization per search for the log determinant, which has to stay
   exact because most line-search decisions are within 1e-3 nats, and
   preconditioned CG for the solves. At 500 6-D trials a GP fit goes from
   6.9 to 3.4 s and a psychometric fit from 168 to 43 s on an idle core.
   Opt-in because on the psychometric model's flat lengthscale ridge the
   tolerance-level differences end a fit at a slightly different point
   (log marginal -68.503 against -68.500, threshold 1.318 against
   1.314 dB); the default path is bit-identical to v0.13.1.
7. Snapshots for the GP and QUEST+ handles, in the shape of
   `ytr_save` / `ytr_open_saved`, so a session resumes without replay. The
   GP test resumes 132 sessions over 11 configurations, and the QUEST+
   test cuts 5 configurations at 4 trials each; every resume is
   byte-identical to the uninterrupted run under gcc and MSVC.

Left as they are on purpose: the further look-ahead acquisitions
(GlobalMI, the SUR family) beyond EAVC and LocalMI; independent
multi-outcome models, which are K handles; variational inference, which
PCG makes unnecessary at session scale; and AEPsych's server, database
and plotting layer. A server exists there because the model is too slow
to run in the experiment process; these headers fit a frame, so the
experiment calls them directly, and a MATLAB or Python session has the
MEX or the binding. Persistence is the snapshot plus the caller's own
data file.

## References

- Bryan, B., et al. (2005). Active learning for identifying function
  threshold boundaries. NIPS.
- Cunningham, J. P., Shenoy, K. V., & Sahani, M. (2008). Fast Gaussian
  process methods for point process intensity estimation. ICML.
- Gardner, J. R., et al. (2018). GPyTorch: blackbox matrix-matrix Gaussian
  process inference with GPU acceleration. NeurIPS.
- Gotovos, A., et al. (2013). Active learning for level set estimation.
  IJCAI.
- Houlsby, N., et al. (2011). Bayesian active learning for classification
  and preference learning. arXiv:1112.5745.
- Kaernbach, C. (1991). Simple adaptive testing with the weighted up-down
  method. Perception & Psychophysics 49, 227-229.
- Keeley, S., et al. (2023). A semi-parametric model for decision making in
  high-dimensional sensory discrimination tasks. AAAI.
- Kesten, H. (1958). Accelerated stochastic approximation. Annals of
  Mathematical Statistics 29, 41-59.
- Klein, S. A. (2001). Measuring, estimating, and understanding the
  psychometric function: a commentary. Perception & Psychophysics 63,
  1421-1455.
- Kontsevich, L. L., & Tyler, C. W. (1999). Bayesian adaptive estimation
  of psychometric slope and threshold. Vision Research 39, 2729-2737.
- Lesmes, L. A., et al. (2010). Bayesian adaptive estimation of the
  contrast sensitivity function: the quick CSF method. Journal of Vision
  10(3):17.
- Letham, B., et al. (2022). Look-ahead acquisition functions for Bernoulli
  level set estimation. AISTATS.
- Levitt, H. (1971). Transformed up-down methods in psychoacoustics.
  JASA 49, 467-477.
- Nickisch, H., & Rasmussen, C. E. (2008). Approximations for binary
  Gaussian process classification. JMLR 9, 2035-2078.
- Owen, L., et al. (2021). Adaptive nonparametric psychophysics.
  arXiv:2104.09549.
- Prins, N. (2013). The psi-marginal adaptive method. Journal of Vision
  13(7):3.
- Rasmussen, C. E., & Williams, C. K. I. (2006). Gaussian Processes for
  Machine Learning. MIT Press. Chapters 3 and 5.
- Treutwein, B. (1995). Adaptive psychophysical procedures. Vision
  Research 35, 2503-2522.
- Watson, A. B. (2017). QUEST+: a general multidimensional Bayesian
  adaptive psychometric method. Journal of Vision 17(3):10.
- Watson, A. B., & Pelli, D. G. (1983). QUEST: a Bayesian adaptive
  psychometric method. Perception & Psychophysics 33, 113-120.
- Williams, C. K. I., & Barber, D. (1998). Bayesian classification with
  Gaussian processes. IEEE PAMI 20, 1342-1351.
