// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// One setting row. It shows the owner's value and sends the user's changes through an <see cref="ISettingBackend"/>.
/// UI thread only.
/// </summary>
/// <remarks>
/// Echo and coalescing rule (P21): every local edit sets <c>editingUntil = now + 300 ms</c> and calls
/// <see cref="ISettingBackend.Set"/> at once (the worker coalesces per key; there is no time throttle).
/// <see cref="OnEngineValue"/> always stores the value, but shows it only when no set is in flight and the edit window
/// has passed, so echoes of a drag never move the control under the user's finger. A <see cref="TimeProvider"/> timer
/// at <c>editingUntil</c> posts to the UI dispatcher, which then snaps the display to the engine value; the timer thread
/// never touches this object's state. A failed set shows the engine's message, reverts the display and ends the edit
/// window; the next successful change clears the message. Nothing shown from the owner (an echo, a catalog update) is
/// ever sent back. After a local edit the display snaps to the owner value only once the owner has reported a value
/// since that edit: a successful <c>done</c> usually reaches the UI before the <c>SETTING_CHANGED</c> echo, and
/// <see cref="EngineValue"/> then still holds the pre-edit value, which must not flash back.
/// </remarks>
public sealed class SettingViewModel : ObservableObject, IDisposable
{
    /// <summary>How long after a local edit engine echoes are stored but not shown.</summary>
    public static readonly TimeSpan EditWindow = TimeSpan.FromMilliseconds(300);

    /// <summary>How long a typed file path's existence check may take before the path is refused.</summary>
    public static readonly TimeSpan FileCheckTimeout = TimeSpan.FromSeconds(3);

    private const string Refresh = "refresh";
    private static string NothingFound => ShellText.Get(HelpKeys.SettingNothingFound);
    private static string NothingAvailable => ShellText.Get(HelpKeys.SettingNothingAvailable);
    private static string PickerFailed => ShellText.Get(HelpKeys.SettingPickerFailed);
    private static string ActionFailed => ShellText.Get(HelpKeys.SettingActionFailed);

    private static readonly JsonElement NullValue = Parse("null");
    private static readonly JsonWriterOptions WriterOptions = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    private readonly ISettingBackend backend;
    private readonly IFilePicker picker;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private SettingDescriptor descriptor;
    private ITimer? editTimer;
    private DateTimeOffset editingUntil = DateTimeOffset.MinValue;
    private int inFlight;
    private bool echoSinceEdit = true;
    private bool applying;
    private bool disposed;
    private bool ownerHasRefresh;
    private int fileCheck;

    private bool isShown;
    private bool isPinned;
    private string? error;
    private string valueText = "";
    private bool isBusy;
    private bool boolValue;
    private double numberValue;
    private string textValue = "";
    private OptionViewModel? selectedOption;
    private double frequencyHz;

    public SettingViewModel(SettingDescriptor d, JsonElement engineValue, ISettingBackend backend, IFilePicker picker, IUiDispatcher ui, TimeProvider time)
    {
        descriptor = d ?? throw new ArgumentNullException(nameof(d));
        this.backend = backend ?? throw new ArgumentNullException(nameof(backend));
        this.picker = picker ?? throw new ArgumentNullException(nameof(picker));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        Kind = ControlKindMapper.Map(d);
        Options = BuildOptions(d);
        EngineValue = Copy(engineValue);
        Telemetry = NullValue;
        InvokeCommand = new AsyncRelayCommand(InvokeAsync);
        TogglePinCommand = new RelayCommand(TogglePin);
        BrowseCommand = new AsyncRelayCommand(BrowseAsync);
        Show(Kind == ControlKind.Readout ? Telemetry : EngineValue);
    }

    /// <summary>Raised by <see cref="TogglePinCommand"/> with the requested pin state. The panel checks and applies it.</summary>
    public event Action<SettingViewModel, bool>? PinToggled;

    public SettingId Id => descriptor.Id;

    public SettingDescriptor Descriptor => descriptor;

    public ControlKind Kind { get; private set; }

    /// <summary>The label as shown: the descriptor's English, or the pseudo-locale's version of it (5a P10).</summary>
    public string Label => HelpResolver.Label(descriptor, HelpPack.Current);

    public string Unit => descriptor.Unit;

    public SettingHelp Help => descriptor.Help;

    public IReadOnlyList<OptionViewModel> Options { get; private set; }

    /// <summary>The control's lower bound (0 for a Percent control).</summary>
    public double Minimum => Kind == ControlKind.Percent ? 0 : descriptor.Min;

    /// <summary>The control's upper bound (100 for a Percent control).</summary>
    public double Maximum => Kind == ControlKind.Percent ? 100 : descriptor.Max;

    /// <summary>The slider's <c>StepFrequency</c>: <c>step &gt; 0 ? step : (max − min) / 100</c>, in the control's units.</summary>
    public double Step
    {
        get
        {
            double step = descriptor.Step > 0 ? descriptor.Step : (descriptor.Max - descriptor.Min) / 100;
            return Kind == ControlKind.Percent ? step * 100 : step;
        }
    }

    /// <summary>The owner's latest value (shown unless the user is editing).</summary>
    public JsonElement EngineValue { get; private set; }

    /// <summary>The latest readout (<c>null</c> when unavailable).</summary>
    public JsonElement Telemetry { get; private set; }

    /// <summary>Set by the panel when the owner has an action named <c>refresh</c> (it changes <see cref="EmptyStateText"/>).</summary>
    public bool OwnerHasRefresh
    {
        get => ownerHasRefresh;
        set
        {
            if (SetProperty(ref ownerHasRefresh, value))
            {
                OnPropertyChanged(nameof(EmptyStateText));
            }
        }
    }

    public bool IsShown
    {
        get => isShown;
        set => SetProperty(ref isShown, value);
    }

    public bool IsPinned
    {
        get => isPinned;
        set => SetProperty(ref isPinned, value);
    }

    /// <summary>True when the user may pin this setting into Simple mode (<see cref="TierFilter.CanPin"/>).</summary>
    public bool CanPin => TierFilter.CanPin(descriptor);

    /// <summary>The owner's message for the last failed change or action; null after a success.</summary>
    public string? Error
    {
        get => error;
        private set => SetProperty(ref error, value);
    }

    public string ValueText
    {
        get => valueText;
        private set => SetProperty(ref valueText, value);
    }

    /// <summary>True while an action or the file picker runs.</summary>
    public bool IsBusy
    {
        get => isBusy;
        private set => SetProperty(ref isBusy, value);
    }

    /// <summary>What a Choice with no options shows; empty otherwise.</summary>
    public string EmptyStateText =>
        Kind == ControlKind.Choice && Options.Count == 0 ? (ownerHasRefresh ? NothingFound : NothingAvailable) : "";

    public bool BoolValue
    {
        get => boolValue;
        set
        {
            if (SetProperty(ref boolValue, value) && !applying && Kind == ControlKind.Toggle)
            {
                Edit(Write(w => w.WriteBooleanValue(value)));
            }
        }
    }

    /// <summary>The number shown by a Number, Slider, Percent (0..100) or Frequency control.</summary>
    public double NumberValue
    {
        get => numberValue;
        set
        {
            if (!applying && !double.IsFinite(value))
            {
                SetProperty(ref numberValue, value);
                Show(EngineValue); // a cleared NumberBox (NaN) shows the owner value again
                return;
            }

            if (SetProperty(ref numberValue, value) && !applying && double.IsFinite(value))
            {
                switch (Kind)
                {
                    case ControlKind.Number:
                    case ControlKind.Slider:
                    case ControlKind.Frequency:
                        Edit(WriteNumber(value));
                        break;
                    case ControlKind.Percent:
                        Edit(WriteNumber(Math.Round(value / 100, 9)));
                        break;
                }
            }
        }
    }

    public string TextValue
    {
        get => textValue;
        set
        {
            value ??= "";
            if (SetProperty(ref textValue, value) && !applying && Kind is ControlKind.Text or ControlKind.File or ControlKind.Folder or ControlKind.Color)
            {
                if (Kind == ControlKind.File)
                {
                    SubmitFile(value);
                }
                else if (Kind == ControlKind.Folder)
                {
                    SubmitFolder(value);
                }
                else
                {
                    Edit(WriteString(value));
                }
            }
        }
    }

    /// <summary>
    /// A typed, pasted or picked folder: trimmed and one pair of surrounding quotes taken off (Explorer's "Copy as
    /// path"), then checked with the engine's own rules (<see cref="FolderPath"/>) and sent only when it passes;
    /// <c>""</c> goes back to the default folder. A refused folder shows why and the owner's folder again. The folder
    /// need not exist: the module creates it when it first needs it.
    /// </summary>
    private void SubmitFolder(string raw)
    {
        string path = FolderPath.Clean(raw);
        if (FolderPath.Problem(path) is { } problem)
        {
            Error = FolderPath.Sentence(problem);
            Show(EngineValue);
            return;
        }

        if (!string.Equals(path, raw, StringComparison.Ordinal))
        {
            Apply(() => TextValue = path);
        }

        Edit(WriteString(path));
    }

    /// <summary>
    /// A typed, pasted or picked path: it must be a full local path (<see cref="LocalFilePath"/>) to a file that exists.
    /// The existence check runs off the UI thread, bounded by <see cref="FileCheckTimeout"/>; only the latest path is
    /// sent. A refused path shows a plain message and the owner's path again; nothing is sent.
    /// </summary>
    private void SubmitFile(string raw)
    {
        int ticket = ++fileCheck;
        if (!LocalFilePath.TryNormalize(raw, descriptor.FileExtensions, out string path, out string? problem))
        {
            if (problem is not null)
            {
                Error = problem;
            }

            Show(EngineValue);
            return;
        }

        Apply(() => TextValue = path);
        Func<string, bool> exists = FileExists;
        Task<bool> check = Task.Run(() => exists(path));
        Task timeout = Task.Delay(FileCheckTimeout, time);
        _ = Task.WhenAny(check, timeout).ContinueWith(
            first =>
            {
                bool? found = first.Result == check && check.IsCompletedSuccessfully ? check.Result : null;
                ui.Post(() => FinishFile(ticket, path, found));
            },
            CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
    }

    /// <summary>UI thread: the existence check of <paramref name="path"/> ended (null: it timed out or failed).</summary>
    private void FinishFile(int ticket, string path, bool? found)
    {
        if (disposed || ticket != fileCheck)
        {
            return; // a newer path replaced it
        }

        if (found == true)
        {
            Edit(WriteString(path));
            return;
        }

        Error = found == false ? LocalFilePath.Missing : LocalFilePath.Slow;
        Show(EngineValue);
    }

    public OptionViewModel? SelectedOption
    {
        get => selectedOption;
        set
        {
            if (SetProperty(ref selectedOption, value) && !applying && value is not null && Kind is ControlKind.Choice or ControlKind.Segmented)
            {
                Edit(WriteString(value.Value));
            }
        }
    }

    public double FrequencyHz
    {
        get => frequencyHz;
        set
        {
            if (!applying && !double.IsFinite(value))
            {
                SetProperty(ref frequencyHz, value);
                Show(EngineValue);
                return;
            }

            if (SetProperty(ref frequencyHz, value) && !applying && double.IsFinite(value) && Kind == ControlKind.Frequency)
            {
                Edit(WriteNumber(value));
            }
        }
    }

    /// <summary>Whether a file exists. It runs off the UI thread (a path may be slow to reach); tests replace it.</summary>
    public Func<string, bool> FileExists { get; set; } = File.Exists;

    public IAsyncRelayCommand InvokeCommand { get; }

    public IRelayCommand TogglePinCommand { get; }

    public IAsyncRelayCommand BrowseCommand { get; }

    /// <summary>The owner reported a value (an echo, a catalog update). Stored always; shown unless the user is editing.</summary>
    public void OnEngineValue(JsonElement v)
    {
        EngineValue = Copy(v);
        echoSinceEdit = true;
        if (Kind != ControlKind.Readout && !Editing)
        {
            Show(EngineValue);
        }
    }

    /// <summary>A new readout. A Readout row shows it.</summary>
    public void OnTelemetry(JsonElement v)
    {
        Telemetry = Copy(v);
        if (Kind == ControlKind.Readout)
        {
            Show(Telemetry);
        }
    }

    /// <summary>The owner changed the descriptor (visibility, options, range). The row keeps its identity.</summary>
    public void UpdateDescriptor(SettingDescriptor d)
    {
        ArgumentNullException.ThrowIfNull(d);
        if (d.Id != descriptor.Id)
        {
            throw new ArgumentException($"descriptor {d.Id} does not belong to {descriptor.Id}", nameof(d));
        }

        if (ReferenceEquals(d, descriptor))
        {
            return;
        }

        SettingDescriptor old = descriptor;
        string? chosen = selectedOption?.Value; // the user's choice, before a list control can clear it below
        descriptor = d;
        Kind = ControlKindMapper.Map(d);

        // A bound control may move its own value while these are announced (a slider clamping into a new range, a list
        // losing its selection) and write it back from inside the notification. That is not the user's edit, so it is
        // shown at most, never sent; the owner's value is shown again below.
        Apply(() =>
        {
            if (!old.Options.SequenceEqual(d.Options))
            {
                Options = BuildOptions(d);
                OnPropertyChanged(nameof(Options));
            }

            OnPropertyChanged(nameof(Descriptor));
            OnPropertyChanged(nameof(Kind));
            OnPropertyChanged(nameof(Label));
            OnPropertyChanged(nameof(Unit));
            OnPropertyChanged(nameof(Help));
            OnPropertyChanged(nameof(Minimum));
            OnPropertyChanged(nameof(Maximum));
            OnPropertyChanged(nameof(Step));
            OnPropertyChanged(nameof(CanPin));
            OnPropertyChanged(nameof(EmptyStateText));
        });

        if (Kind == ControlKind.Readout)
        {
            Show(Telemetry);
        }
        else if (!Editing)
        {
            Show(EngineValue);
        }
        else
        {
            // Keep the user's value, but select it from the new option list.
            Apply(() => SelectedOption = Find(Options, chosen));
        }
    }

    public void Dispose()
    {
        disposed = true;
        editTimer?.Dispose();
        editTimer = null;
    }

    private bool Editing => inFlight > 0 || time.GetUtcNow() < editingUntil;

    private static OptionViewModel[] BuildOptions(SettingDescriptor d) =>
        d.Options.Select(o => HelpResolver.Option(o, HelpPack.Current)).Select(o => new OptionViewModel(o.Value, o.Label, o.Help)).ToArray();

    private static OptionViewModel? Find(IReadOnlyList<OptionViewModel> options, string? value) =>
        value is null ? null : options.FirstOrDefault(o => string.Equals(o.Value, value, StringComparison.Ordinal));

    private static JsonElement Parse(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.Clone();
    }

    private static JsonElement Copy(JsonElement v) => v.ValueKind == JsonValueKind.Undefined ? NullValue : v.Clone();

    private static string? Write(Action<Utf8JsonWriter> write)
    {
        var buf = new ArrayBufferWriter<byte>();
        try
        {
            using (var w = new Utf8JsonWriter(buf, WriterOptions))
            {
                write(w);
            }
        }
        catch (ArgumentException)
        {
            return null; // text that is not valid UTF-16 (a lone surrogate)
        }

        return Encoding.UTF8.GetString(buf.WrittenSpan);
    }

    private string? WriteNumber(double x) =>
        descriptor.Type == SettingType.Int ? Write(w => w.WriteNumberValue((long)Math.Round(x, MidpointRounding.AwayFromZero))) : Write(w => w.WriteNumberValue(x));

    private static string? WriteString(string s) => Write(w => w.WriteStringValue(s));

    /// <summary>A local edit: show it, open the edit window and send it at once.</summary>
    private void Edit(string? json)
    {
        if (json is null)
        {
            Error = ShellText.Get(HelpKeys.SettingValueUnusable);
            Show(EngineValue);
            return;
        }

        JsonElement local = Parse(json);
        Show(local);
        editingUntil = time.GetUtcNow() + EditWindow;
        echoSinceEdit = false;
        ArmTimer();
        inFlight++;
        backend.Set(descriptor.Id, json, OnDone);
    }

    private void OnDone(EngineResult r)
    {
        if (disposed)
        {
            return;
        }

        if (inFlight > 0)
        {
            inFlight--;
        }

        if (!r.Ok)
        {
            Error = string.IsNullOrEmpty(r.Message) ? null : r.Message; // an empty refusal (a "no" to the LAN warning) just snaps back
            editingUntil = DateTimeOffset.MinValue;
            Show(EngineValue);
            return;
        }

        Error = null;
        if (!Editing && echoSinceEdit)
        {
            Show(EngineValue);
        }
    }

    private void ArmTimer()
    {
        if (disposed)
        {
            return;
        }

        if (editTimer is null)
        {
            editTimer = time.CreateTimer(_ => ui.Post(OnEditWindowEnded), null, EditWindow, Timeout.InfiniteTimeSpan);
        }
        else
        {
            editTimer.Change(EditWindow, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>UI thread (posted by the timer).</summary>
    private void OnEditWindowEnded()
    {
        if (disposed || Kind == ControlKind.Readout || Editing || !echoSinceEdit)
        {
            // A newer edit re-armed the timer, a set is in flight (its done snaps the display), or the owner has not
            // reported since the edit (its echo shows directly when it arrives).
            return;
        }

        Show(EngineValue);
    }

    private async Task InvokeAsync()
    {
        if (Kind != ControlKind.Action)
        {
            return;
        }

        IsBusy = true;
        try
        {
            EngineResult r = await backend.InvokeAsync(descriptor.Id).ConfigureAwait(true);
            Error = r.Ok ? null : string.IsNullOrWhiteSpace(r.Message) ? ActionFailed : r.Message; // a refusal always says something
        }
#pragma warning disable CA1031 // A failing backend must not crash the app from a command: report it on the row.
        catch (Exception)
#pragma warning restore CA1031
        {
            Error = ActionFailed;
        }
        finally
        {
            IsBusy = false;
        }
    }

    private void TogglePin()
    {
        bool want = !IsPinned;
        if (want && !CanPin)
        {
            return;
        }

        PinToggled?.Invoke(this, want);
    }

    private async Task BrowseAsync()
    {
        if (Kind is not (ControlKind.File or ControlKind.Folder))
        {
            return;
        }

        IsBusy = true;
        string? path;
        try
        {
            path = Kind == ControlKind.Folder
                ? await picker.PickFolderAsync().ConfigureAwait(true)
                : await picker.PickFileAsync(descriptor.FileExtensions).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A picker can throw (for example COMException without a window): report it, send nothing.
        catch (Exception)
#pragma warning restore CA1031
        {
            Error = PickerFailed;
            return;
        }
        finally
        {
            IsBusy = false;
        }

        if (path is not null)
        {
            TextValue = path;
        }
    }

    private void Apply(Action set)
    {
        bool was = applying;
        applying = true;
        try
        {
            set();
        }
        finally
        {
            applying = was;
        }
    }

    /// <summary>Shows <paramref name="v"/> in every typed property, without sending anything.</summary>
    private void Show(JsonElement v)
    {
        Apply(() =>
        {
            switch (v.ValueKind)
            {
                case JsonValueKind.True:
                case JsonValueKind.False:
                    BoolValue = v.GetBoolean();
                    break;
                case JsonValueKind.Number:
                    double x = v.GetDouble();
                    if (double.IsFinite(x))
                    {
                        NumberValue = Kind == ControlKind.Percent ? Math.Round(x * 100, 9) : x;
                        FrequencyHz = x;
                    }

                    break;
                case JsonValueKind.String:
                    TextValue = v.GetString() ?? "";
                    break;
            }

            string raw = v.ValueKind switch
            {
                JsonValueKind.String => v.GetString() ?? "",
                JsonValueKind.Undefined or JsonValueKind.Null => "",
                _ => v.GetRawText(),
            };
            SelectedOption = v.ValueKind is JsonValueKind.Undefined or JsonValueKind.Null ? null : Find(Options, raw);
            ValueText = global::ZeeSDR.Shell.Text.ValueText.Format(descriptor, v);
        });
    }
}
