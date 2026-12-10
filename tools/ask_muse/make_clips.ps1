param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$dir = [IO.Directory]::CreateDirectory($OutputDirectory).FullName
$format = [System.Speech.AudioFormat.SpeechAudioFormatInfo]::new(
    16000, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,
    [System.Speech.AudioFormat.AudioChannel]::Mono)

# Hold out both the second voice and its question texts from training.
$train = @('ask muse', 'ask muse what time is it', 'ask muse where is the library',
    'ask muse how cold is it', 'ask muse what day is it', 'ask muse how far is home',
    'ask muse for a joke', 'ask muse how long is a mile', 'ask muse when is dinner',
    'ask muse who is calling', 'ask muse where is my car', 'ask muse to tell a story',
    'ask muse about the moon', 'ask muse for the news', 'ask muse what should I cook',
    'ask muse why is grass green', 'ask me for help', 'ask music fans',
    'ask my friend', 'add task buy milk', 'task manager', 'play music',
    'what is a museum', 'send a message', 'write this down', 'hey nachos',
    'I can ask muse', 'please ask muse', 'ask muse please', 'let us ask muse')
$test = @('ask muse', 'ask muse what color is the sky', 'ask muse how deep is the ocean',
    'ask muse where is my phone', 'ask muse what is two plus two',
    'ask muse how hot is the sun', 'ask muse for a recipe', 'ask muse when is lunch',
    'ask me what color it is', 'ask my sister', 'ask musicians for advice',
    'task me with it', 'visit the museum', 'play some music', 'add task call mom',
    'what is the weather')
$synth = [System.Speech.Synthesis.SpeechSynthesizer]::new()
try {
    $rows = foreach ($split in 'train','test') {
        $items = if ($split -eq 'train') { $train } else { $test }
        $voice = if ($split -eq 'train') { 'David' } else { 'Zira' }
        $rates = if ($split -eq 'train') { -2,0,2 } else { 0 }
        $synth.SelectVoice("Microsoft $voice Desktop")
        foreach ($rate in $rates) {
            $synth.Rate = $rate
            for ($i = 0; $i -lt $items.Count; $i++) {
                $file = "$voice-$rate-$i.wav"
                $synth.SetOutputToWaveFile((Join-Path $dir $file), $format)
                $synth.Speak($items[$i])
                $synth.SetOutputToNull()
                [pscustomobject]@{split=$split; file=$file; reference=$items[$i].ToLowerInvariant()}
            }
        }
    }
    $rows | Export-Csv (Join-Path $dir 'manifest.csv') -NoTypeInformation
} finally { $synth.Dispose() }
