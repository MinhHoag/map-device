param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$dir = [IO.Directory]::CreateDirectory($OutputDirectory).FullName
$voice = New-Object -ComObject SAPI.SpVoice
$token = New-Object -ComObject SAPI.SpObjectToken
$token.SetId('HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens\MSTTS_V110_enUS_MarkM')
$voice.Voice = $token
$prompts = @('ask muse', 'ask muse what color is the sky', 'ask muse what is ten plus three',
    'ask muse how far is the beach', 'ask muse when does the train leave',
    'ask muse who wrote this book', 'ask muse where is my bag',
    'ask muse for tomorrow morning', 'ask muse why is the moon bright',
    'ask me about the sky', 'ask my teacher tomorrow', 'ask the music teacher',
    'ask musicians to play', 'open the museum', 'add task wash dishes',
    'task manager is open', 'play my music', 'hey nachos add task buy milk')
$rows = for ($i = 0; $i -lt $prompts.Count; $i++) {
    $file = "Mark-$i.wav"
    $stream = New-Object -ComObject SAPI.SpFileStream
    $stream.Format.Type = 18 # SAFT16kHz16BitMono
    $stream.Open((Join-Path $dir $file), 3, $false)
    try {
        $voice.AllowAudioOutputFormatChangesOnNextSet = $false
        $voice.AudioOutputStream = $stream
        [void]$voice.Speak($prompts[$i])
    } finally { $stream.Close() }
    [pscustomobject]@{file=$file; reference=$prompts[$i]}
}
$rows | Export-Csv (Join-Path $dir 'manifest.csv') -NoTypeInformation
